/*
 * MeshCore: chat over LoRa with every MeshCore device in range, modelled on
 * the MeshCore companion app. The OS runs the node and keeps the messages
 * (on the microSD card), so they also come in while the app is closed.
 *
 * Screens: chats (public channel first, then by latest message, with unread
 * counts), a chat (date and unread dividers, tap a message for details,
 * drafts, quick messages), message details (path, signal, repeats, resend,
 * reply with @mention, block the sender, delete), contacts (filter by type
 * and favourites, sort, search), contact details (key, path, position,
 * favourite, mute, ping, trace, path by hand, share as QR code and link,
 * forget), adding contacts by key or link (also from clipboard.txt on the
 * card), channel settings (rename, share, notifications, retention,
 * participants, blocked senders, clear, remove), search over all messages and
 * the node settings (name, own position, automatic advert, flood scope, export
 * and import). Repeaters, rooms and sensors: login, status, telemetry, regions
 * and a console for commands; rooms show their posts in their chat. Every
 * contact can be asked for telemetry. Positions: contacts by distance and
 * direction from the own position.
 */
#include <stdio.h>
#include <string.h>

#include "app_meshcore.h"
#include "meshcore_texts.h"

static mc_app_t *s_app;
#define T(id) mc_gate_text(s_app, &meshcore_texts, T_##id)

const mc_app_manifest_t app_meshcore_manifest = {
    .id = "os.mosscode.meshcore",
    .name = "MeshCore",
    .version = "0.8.0",
    .caps = MC_CAP_LORA_TX | MC_CAP_LORA_RX | MC_CAP_SD, /* SD: links in clipboard.txt */
    .psram_kib = 32,
    .stack_kib = 8,
    .icon = MC_ICON_TOWER,
    .texts = &meshcore_texts,
    .name_text = T_TITLE,
};

enum {
    MAX_TAPS = 44,
    MAX_CHATS = 16,
    MAX_CONTACTS_SHOWN = 16,
    CHAT_PAGE = 8,        /* messages per page of a chat */
    SEARCH_HITS = 12,
    QUICK_MAX = 6,
    QUICK_LEN = 48,
    PREVIEW = 40,         /* bytes of a message shown in the chat list */
    POLL_MS = 1000,
    KEY_HEX = 2 * MC_GATE_MESH_KEY_LEN + 1,
    LINK_MAX = 256,
    CLIP_MAX = 1024,      /* bytes of clipboard.txt read */
};

#define CLIPBOARD "clipboard.txt"

typedef enum {
    S_HOME, S_CHAT, S_MESSAGE, S_CONTACTS, S_CONTACT, S_CHANNEL, S_SETTINGS, S_QUICK, S_SEARCH, S_ADD,
    S_NEW_CONTACT, S_REMOTE, S_CONSOLE, S_MAP, S_REGIONS,
} screen_t;

typedef enum {
    A_NONE, A_BACK, A_CHAT, A_CONTACTS, A_ADD, A_SEARCH, A_SETTINGS, A_UNREAD_ONLY,
    A_MESSAGE, A_OLDER, A_QUICK, A_CHAT_INFO, A_REPLY, A_RESEND, A_BLOCK, A_DELETE,
    A_CONTACT, A_FILTER, A_SORT, A_WRITE, A_FAVOURITE, A_MUTE, A_RESET_PATH, A_SHARE, A_FORGET,
    A_NOTIFY, A_KEEP, A_UNBLOCK, A_CLEAR, A_REMOVE_CHANNEL,
    A_ADVERT, A_ADVERT_LOCAL, A_NEW_CONTACTS, A_EDIT_QUICK, A_QUICK_PICK,
    A_NEW_CONTACT, A_NEW_TYPE, A_CLIPBOARD, A_COPY, A_PING, A_TRACE, A_SHARE_POS, A_AUTO_ADVERT,
    A_REMOTE, A_LOGIN_GUEST, A_LOGOUT, A_STATUS, A_TELEMETRY, A_REGIONS, A_CONSOLE, A_REGION_PICK, A_CLI_PICK,
    A_MAP, A_SCOPE_CLEAR, A_EXPORT, A_IMPORT,
    A_CHAN_SCOPE, A_ACCESS, A_NEIGHBOURS, A_REGIONS_EDIT, A_REGION_REMOVE, A_REGIONS_SAVE,
} action_t;

typedef enum { F_ALL, F_FAVOURITES, F_CHAT, F_REPEATER, F_ROOM, F_SENSOR, F_COUNT_ } filter_t;

typedef struct {
    mc_ui_id_t id;
    uint8_t action;
    int32_t arg;
} tap_t;

typedef struct {
    uint8_t channel;  /* slot, MC_GATE_MESH_DIRECT or MC_GATE_MESH_GONE */
    uint8_t key[MC_GATE_MESH_KEY_LEN];
    char name[32];
    uint32_t newest;  /* seq of its newest message, 0 none */
    uint16_t unread;
    bool mention;
    char preview[PREVIEW + 8];
} chat_t;

typedef struct {
    mc_app_t *app;
    screen_t screen;
    mc_ui_id_t root[MAX_TAPS];   /* widgets on the page */
    int n_root;
    tap_t taps[MAX_TAPS];
    int n_taps;
    mc_ui_id_t input;            /* the input of the screen, 0 none */
    mc_ui_id_t input2;           /* a second one (position, key, password), 0 none */
    mc_ui_id_t input3;           /* a third one (scope), 0 none */
    mc_ui_id_t confirm;          /* tapped once, waiting for the second tap */
    const char *hint;            /* result of the last action, shown once */
    char hint_buf[128];          /* for hints with numbers */
    uint32_t seen;               /* signature of what the page shows */

    /* the open chat */
    uint8_t chat_channel;
    uint8_t chat_key[MC_GATE_MESH_KEY_LEN];
    char chat_name[32];
    int older;                   /* pages back from the newest */
    uint32_t msg_seq;            /* message of the details screen */
    char reply[48];              /* prefilled text of the compose input */
    char compose[MC_UI_TEXTAREA_BUF];   /* text of the compose area */
    char compose_old[MC_UI_TEXTAREA_BUF]; /* its saved draft */
    bool chan_scope_own;         /* channel settings: "own scope" chosen, name still to type */

    /* lists */
    bool unread_only;
    uint8_t filter, sort_by_name;
    char contact_query[32];
    uint8_t contact_key[MC_GATE_MESH_KEY_LEN];
    screen_t contact_from;
    bool share_shown;
    bool probing;                /* a ping or trace of this contact was started here */
    uint8_t probe_seen;          /* its state when the page was built */
    bool remote_mine;            /* a login or request to this contact was started here */
    uint8_t remote_seen;         /* its state when the page was built */
    char new_name[32];           /* new contact: the name typed first */
    uint8_t new_type;            /* new contact: 0 chat .. 3 sensor */
    char query[MC_UI_INPUT_BUF];
    bool quick_pick;             /* quick messages: tap sends (else: tap deletes) */
    char quick[QUICK_MAX][QUICK_LEN];
    int n_quick;
    uint8_t keys[MAX_CONTACTS_SHOWN][MC_GATE_MESH_KEY_LEN];

    chat_t chats[MAX_CHATS];
    int n_chats;
    mc_gate_mesh_message_ex_t msg;   /* scratch, too big for the stack */
    mc_gate_mesh_contact_info_t info;
    mc_gate_mesh_remote_t remote;
    char text[512];
    char link[LINK_MAX];
    char clip[CLIP_MAX + 1];
} page_t;

static const unsigned TYPE_NAMES[] = {0, T_TYPE_CHAT, T_TYPE_REPEATER, T_TYPE_ROOM, T_TYPE_SENSOR};
static const unsigned FILTER_NAMES[F_COUNT_] = {T_FILTER_ALL,       T_FILTER_FAVOURITES, T_FILTER_CHATS,
                                                T_FILTER_REPEATERS, T_FILTER_ROOMS,      T_FILTER_SENSORS};
static const uint8_t KEEP_DAYS[] = {0, 1, 7, 30};
static const uint16_t ADVERT_HOURS[] = {0, 1, 6, 12, 24};
static const unsigned DEFAULT_QUICK[] = {T_QUICK_OK, T_QUICK_OMW, T_QUICK_FINE, T_QUICK_LATER, T_QUICK_WHERE};
static const char CLI_CHIPS[] = "ver|clock|clock sync|neighbors|get radio|advert";
static const unsigned ROLE_NAMES[4] = {T_ROLE_GUEST, T_ROLE_READONLY, T_ROLE_READWRITE, T_ROLE_ADMIN};
static const unsigned DAYS_SHORT[7] = {T_DAY_SHORT_MO, T_DAY_SHORT_TU, T_DAY_SHORT_WE, T_DAY_SHORT_TH,
                                       T_DAY_SHORT_FR, T_DAY_SHORT_SA, T_DAY_SHORT_SU};
static const unsigned DAYS_LONG[7] = {T_DAY_LONG_MO, T_DAY_LONG_TU, T_DAY_LONG_WE, T_DAY_LONG_TH,
                                      T_DAY_LONG_FR, T_DAY_LONG_SA, T_DAY_LONG_SU};
static const unsigned DIRS[8] = {T_DIR_N, T_DIR_NE, T_DIR_E, T_DIR_SE, T_DIR_S, T_DIR_SW, T_DIR_W, T_DIR_NW};

/* ---- helpers --------------------------------------------------------------- */

/* Text @p id of the table, for ids kept in arrays. */
static const char *text(unsigned id)
{
    return mc_gate_text(s_app, &meshcore_texts, id);
}

/* Numbers as text for mc_text_fmt (the buffer lives to the end of the block). */
static const char *ustr(char *b, unsigned long v)
{
    snprintf(b, 16, "%lu", v);
    return b;
}

static const char *sstr(char *b, long v)
{
    snprintf(b, 16, "%ld", v);
    return b;
}

#define NUM(n) ustr((char[16]){0}, (unsigned long)(n))
#define SNUM(n) sstr((char[16]){0}, (long)(n))

/* "1 contact" / "3 contacts": the text with {1} = @p n, @p one for 1, else @p other. */
static void count_text(char *out, size_t size, unsigned n, unsigned one, unsigned other)
{
    mc_text_fmt(out, size, mc_gate_text_n(s_app, &meshcore_texts, one, other, n), NUM(n));
}

/* Number of hops, in German always plural ("1 Sprünge"). */
static void hops_text(char *out, size_t size, unsigned n)
{
    count_text(out, size, n, T_HOPS_N_ONE, T_HOPS_N_OTHER);
}

/* "Weg unbekannt", "direkt" or "3 Sprünge" for a path length (0xFF: unknown). */
static void path_text(char *out, size_t size, unsigned len)
{
    if (len == 0xFF) {
        mc_text_copy(out, size, T(PATH_UNKNOWN));
    } else if (len == 0) {
        mc_text_copy(out, size, T(PATH_DIRECT));
    } else {
        hops_text(out, size, len);
    }
}

static const char *type_name(uint8_t type)
{
    return type > 0 && type < sizeof(TYPE_NAMES) / sizeof(TYPE_NAMES[0]) ? text(TYPE_NAMES[type]) : "?";
}

static void hex(char *out, const uint8_t *data, size_t n)
{
    static const char digits[] = "0123456789ABCDEF";
    for (size_t i = 0; i < n; i++) {
        out[2 * i] = digits[data[i] >> 4];
        out[2 * i + 1] = digits[data[i] & 15];
    }
    out[2 * n] = '\0';
}

/* Cuts @p s to at most @p max bytes between UTF-8 characters, with "…". */
static void cut(char *s, size_t max)
{
    size_t n = strlen(s);
    if (n <= max) {
        return;
    }
    while (max > 0 && ((unsigned char)s[max] & 0xC0) == 0x80) {
        max--;
    }
    memcpy(s + max, "\xE2\x80\xA6", 4);
}

/* Copies @p src, cut between UTF-8 characters if it does not fit. */
static void copy(char *dst, size_t size, const char *src)
{
    size_t n = strlen(src);
    if (n >= size) {
        n = size - 1;
        while (n > 0 && ((unsigned char)src[n] & 0xC0) == 0x80) {
            n--;
        }
    }
    memcpy(dst, src, n);
    dst[n] = '\0';
}

static char lower(char c)
{
    return c >= 'A' && c <= 'Z' ? (char)(c - 'A' + 'a') : c;
}

/* Case-insensitive (ASCII) substring search. */
static bool contains(const char *hay, const char *needle)
{
    size_t n = strlen(needle);
    for (; *hay; hay++) {
        size_t i = 0;
        while (i < n && hay[i] && lower(hay[i]) == lower(needle[i])) {
            i++;
        }
        if (i == n) {
            return true;
        }
    }
    return n == 0;
}

static bool same_day(const mc_datetime_t *a, const mc_datetime_t *b)
{
    return a->year == b->year && a->month == b->month && a->day == b->day;
}

/* A timestamp as local time; false if it is unknown (no clock on either side). */
static bool local_time(page_t *p, uint32_t epoch, mc_datetime_t *out)
{
    return epoch > 1735689600u /* 2025 */ && mc_gate_time_from_epoch(p->app, epoch, out) == MC_OK;
}

/* "14:05", "gestern 14:05" style is not needed: "Mo 23.11. 14:05" unless today. */
static void when(page_t *p, uint32_t epoch, char *out, size_t size)
{
    mc_datetime_t t, now;
    if (!local_time(p, epoch, &t)) {
        mc_text_copy(out, size, T(TIME_UNKNOWN));
    } else if (mc_gate_time_local(p->app, &now) == MC_OK && same_day(&t, &now)) {
        snprintf(out, size, "%02d:%02d", t.hour, t.minute);
    } else {
        char hm[16];
        snprintf(hm, sizeof(hm), "%02d:%02d", t.hour, t.minute);
        mc_text_fmt(out, size, T(TIME_DATED), text(DAYS_SHORT[t.weekday % 7]), NUM(t.day), NUM(t.month), hm);
    }
}

static bool in_chat(const page_t *p, const mc_gate_mesh_message_t *m)
{
    if (p->chat_channel != MC_GATE_MESH_DIRECT) {
        return m->channel == p->chat_channel;
    }
    return m->channel == MC_GATE_MESH_DIRECT && memcmp(m->key, p->chat_key, MC_GATE_MESH_KEY_LEN) == 0;
}

static bool chat_direct(const page_t *p)
{
    return p->chat_channel == MC_GATE_MESH_DIRECT;
}

/* Console lines (commands to a repeater or room and their replies) are not chat. */
static bool is_cli(const mc_gate_mesh_message_ex_t *x)
{
    return (x->flags & MC_GATE_MESH_MSGF_CLI) != 0;
}

/* Contacts that answer a login: repeater, room, sensor. */
static bool is_server(uint8_t type)
{
    return type >= 2 && type <= 4;
}

/* ---- page building --------------------------------------------------------- */

static mc_ui_id_t add(page_t *p, mc_ui_id_t parent, mc_ui_kind_t kind, const char *text)
{
    mc_ui_id_t id = 0;
    if (mc_gate_ui_add(p->app, parent, kind, text, &id) == MC_OK && parent == MC_UI_ROOT && p->n_root < MAX_TAPS) {
        p->root[p->n_root++] = id;
    }
    return id;
}

static void on_tap(page_t *p, mc_ui_id_t id, action_t action, int32_t arg)
{
    if (id && p->n_taps < MAX_TAPS) {
        p->taps[p->n_taps++] = (tap_t){id, (uint8_t)action, arg};
    }
}

static mc_ui_id_t item(page_t *p, mc_ui_id_t list, const char *text, action_t action, int32_t arg)
{
    mc_ui_id_t id = 0;
    if (mc_gate_ui_add(p->app, list, MC_UI_LIST_ITEM, text, &id) == MC_OK) {
        on_tap(p, id, action, arg);
    }
    return id;
}

static mc_ui_id_t icon_item(page_t *p, mc_ui_id_t list, const char *text, const char *icon, action_t action,
                            int32_t arg)
{
    mc_ui_id_t id = item(p, list, text, action, arg);
    if (id && icon) {
        mc_gate_ui_set_icon(p->app, id, icon);
    }
    return id;
}

static mc_ui_id_t toggle(page_t *p, mc_ui_id_t parent, const char *text, const char *icon, bool on, action_t action)
{
    mc_ui_id_t id = add(p, parent, MC_UI_SWITCH, text);
    mc_gate_ui_set_value(p->app, id, on);
    if (icon) {
        mc_gate_ui_set_icon(p->app, id, icon);
    }
    on_tap(p, id, action, 0);
    return id;
}

static mc_ui_id_t input(page_t *p, mc_ui_id_t parent, const char *placeholder)
{
    p->input = add(p, parent, MC_UI_INPUT, placeholder);
    return p->input;
}

/* Initials for a round icon: first letters of the first two words. */
static void initials(const char *name, char out[8])
{
    size_t o = 0;
    const char *c = name;
    for (int word = 0; word < 2 && o < 6; word++) {
        while (*c == ' ' || *c == '#' || *c == '@' || *c == '-') {
            c++;
        }
        if (!*c) {
            break;
        }
        size_t n = 1;
        while (((unsigned char)c[n] & 0xC0) == 0x80) {
            n++;
        }
        memcpy(out + o, c, n);
        o += n;
        const char *sp = strchr(c, ' ');
        if (!sp) {
            break;
        }
        c = sp;
    }
    out[o] = '\0';
    for (size_t i = 0; i < o; i++) {
        if (out[i] >= 'a' && out[i] <= 'z') {
            out[i] = (char)(out[i] - 'a' + 'A');
        }
    }
    if (!o) {
        memcpy(out, "?", 2);
    }
}

static void clear(page_t *p, screen_t screen)
{
    for (int i = 0; i < p->n_root; i++) {
        mc_gate_ui_remove(p->app, p->root[i]);
    }
    p->n_root = p->n_taps = 0;
    p->input = p->input2 = p->input3 = p->confirm = 0;
    p->screen = screen;
}

static void hint(page_t *p)
{
    if (p->hint) {
        add(p, MC_UI_ROOT, MC_UI_TEXT, p->hint);
        p->hint = NULL;
    }
}

/* First tap asks, the second one acts. */
static bool confirmed(page_t *p, mc_ui_id_t id, const char *question)
{
    if (p->confirm == id) {
        p->confirm = 0;
        return true;
    }
    p->confirm = id;
    mc_gate_ui_set_text(p->app, id, question);
    return false;
}

/* ---- drafts and quick messages (app storage) --------------------------------- */

static void draft_key(const page_t *p, char out[16])
{
    char k[KEY_HEX];
    hex(k, p->chat_key, MC_GATE_MESH_KEY_LEN);
    snprintf(out, 16, "d%02X%s", p->chat_channel, chat_direct(p) ? k : "");
}

static void draft_load(page_t *p, char *out, size_t size);

static void draft_save(page_t *p)
{
    if (p->screen != S_CHAT || !p->input) {
        return;
    }
    char k[16];
    draft_key(p, k);
    p->compose[0] = '\0';
    mc_gate_ui_get_text(p->app, p->input, p->compose, sizeof(p->compose));
    draft_load(p, p->compose_old, sizeof(p->compose_old));
    if (strcmp(p->compose, p->compose_old) != 0) { /* the store is flash: write only changes */
        mc_gate_kv_set(p->app, k, p->compose, strlen(p->compose) + 1);
    }
}

static void draft_load(page_t *p, char *out, size_t size)
{
    char k[16];
    draft_key(p, k);
    size_t len = size;
    if (mc_gate_kv_get(p->app, k, out, &len) != MC_OK || len == 0) {
        out[0] = '\0';
    }
    out[size - 1] = '\0';
}

static void quick_load(page_t *p)
{
    size_t len = sizeof(p->quick);
    p->n_quick = 0;
    if (mc_gate_kv_get(p->app, "quick", p->quick, &len) == MC_OK) {
        p->n_quick = (int)(len / QUICK_LEN);
        for (int i = 0; i < p->n_quick; i++) {
            p->quick[i][QUICK_LEN - 1] = '\0';
        }
        return;
    }
    for (size_t i = 0; i < sizeof(DEFAULT_QUICK) / sizeof(DEFAULT_QUICK[0]); i++) {
        snprintf(p->quick[p->n_quick++], QUICK_LEN, "%s", text(DEFAULT_QUICK[i]));
    }
}

static void quick_save(page_t *p)
{
    mc_gate_kv_set(p->app, "quick", p->quick, (size_t)p->n_quick * QUICK_LEN);
}

/* ---- chats ------------------------------------------------------------------ */

static chat_t *chat_find(page_t *p, uint8_t channel, const uint8_t *key)
{
    for (int i = 0; i < p->n_chats; i++) {
        chat_t *c = &p->chats[i];
        if (c->channel == channel &&
            (channel != MC_GATE_MESH_DIRECT || memcmp(c->key, key, MC_GATE_MESH_KEY_LEN) == 0)) {
            return c;
        }
    }
    return NULL;
}

static chat_t *chat_add(page_t *p, uint8_t channel, const uint8_t *key, const char *name)
{
    if (p->n_chats >= MAX_CHATS) {
        return NULL;
    }
    chat_t *c = &p->chats[p->n_chats++];
    memset(c, 0, sizeof(*c));
    c->channel = channel;
    if (key) {
        memcpy(c->key, key, MC_GATE_MESH_KEY_LEN);
    }
    snprintf(c->name, sizeof(c->name), "%s", name);
    return c;
}

static const char *channel_title(uint8_t slot, const char *name)
{
    return slot == 0 ? T(CHAT_PUBLIC) : name;
}

/* All conversations: the channels, then every contact or removed channel with messages. */
static void chats_collect(page_t *p)
{
    p->n_chats = 0;
    for (uint32_t s = 0; s < MC_GATE_MESH_CHANNELS; s++) {
        mc_gate_mesh_channel_t ch;
        if (mc_gate_mesh_channel(p->app, s, &ch) == MC_OK) {
            chat_add(p, (uint8_t)s, NULL, channel_title((uint8_t)s, ch.name));
        }
    }
    for (uint32_t i = 0; mc_gate_mesh_message_ex(p->app, i, &p->msg) == MC_OK; i++) {
        const mc_gate_mesh_message_t *m = &p->msg.m;
        if (is_cli(&p->msg)) {
            continue;
        }
        chat_t *c = chat_find(p, m->channel, m->key);
        if (!c && m->channel == MC_GATE_MESH_DIRECT) {
            /* named after the contact: in a room, peer is the author of a post */
            bool known = mc_gate_mesh_contact_info(p->app, m->key, &p->info) == MC_OK;
            c = chat_add(p, m->channel, m->key,
                         known ? p->info.name : (p->msg.flags & MC_GATE_MESH_MSGF_ROOM) ? T(TYPE_ROOM) : m->peer);
        } else if (!c && m->channel == MC_GATE_MESH_GONE) {
            c = chat_add(p, m->channel, NULL, T(CHAT_REMOVED));
        }
        if (!c) {
            continue;
        }
        if (!c->newest) {
            c->newest = m->seq;
            const char *who = m->state != MC_GATE_MESH_IN                                    ? T(ME)
                              : m->channel != MC_GATE_MESH_DIRECT                          ? m->peer
                              : (p->msg.flags & MC_GATE_MESH_MSGF_ROOM) ? m->peer : NULL;
            snprintf(p->text, sizeof(p->text), "%s%s%s", who ? who : "", who ? ": " : "", m->text);
            cut(p->text, PREVIEW);
            copy(c->preview, sizeof(c->preview), p->text);
        }
        if (p->msg.flags & MC_GATE_MESH_MSGF_UNREAD) {
            c->unread++;
            c->mention |= (p->msg.flags & MC_GATE_MESH_MSGF_MENTION) != 0;
        }
    }
    /* public channel stays first, then by the latest message */
    for (int i = 2; i < p->n_chats; i++) {
        for (int j = i; j > 1 && p->chats[j].newest > p->chats[j - 1].newest; j--) {
            chat_t t = p->chats[j];
            p->chats[j] = p->chats[j - 1];
            p->chats[j - 1] = t;
        }
    }
}

/* Changes when anything in the log changes (new, read, delivered, repeated, deleted). */
static uint32_t log_signature(page_t *p)
{
    uint32_t h = 2166136261u;
    for (uint32_t i = 0; mc_gate_mesh_message_ex(p->app, i, &p->msg) == MC_OK; i++) {
        uint32_t v[2] = {p->msg.m.seq,
                         (uint32_t)p->msg.m.state | (uint32_t)p->msg.flags << 8 | (uint32_t)p->msg.repeats << 16 |
                             (uint32_t)p->msg.attempt << 24};
        for (int k = 0; k < 2; k++) {
            h = (h ^ v[k]) * 16777619u;
        }
    }
    mc_gate_mesh_info_t info;
    if (mc_gate_mesh_info(p->app, &info) == MC_OK) {
        h = (h ^ info.contacts) * 16777619u;
    }
    return h;
}

/* ---- screens ---------------------------------------------------------------- */

static void show(page_t *p, screen_t screen);

/* Icon of a conversation: the public channel, a channel, removed channels, or a contact's initials. */
static void chat_icon(const chat_t *c, char out[8])
{
    if (c->channel == 0) {
        memcpy(out, MC_ICON_TOWER, sizeof(MC_ICON_TOWER));
    } else if (c->channel == MC_GATE_MESH_GONE) {
        memcpy(out, MC_ICON_TRASH, sizeof(MC_ICON_TRASH));
    } else if (c->channel != MC_GATE_MESH_DIRECT) {
        memcpy(out, MC_ICON_HASHTAG, sizeof(MC_ICON_HASHTAG));
    } else {
        initials(c->name, out);
    }
}

static void show_home(page_t *p)
{
    mc_gate_mesh_info_t info;
    mc_err_t err = mc_gate_mesh_info(p->app, &info);
    add(p, MC_UI_ROOT, MC_UI_HEADING, "MeshCore");
    if (err != MC_OK || !info.ready) {
        add(p, MC_UI_ROOT, MC_UI_TEXT, T(HOME_NORADIO));
        return;
    }
    char key[8], count[40];
    snprintf(key, sizeof(key), "%02X%02X%02X", info.key[0], info.key[1], info.key[2]);
    count_text(count, sizeof(count), (unsigned)info.contacts, T_CONTACTS_COUNT_ONE, T_CONTACTS_COUNT_OTHER);
    mc_text_fmt(p->text, sizeof(p->text), T(HOME_ME), info.name, key, count);
    add(p, MC_UI_ROOT, MC_UI_TEXT, p->text);
    hint(p);
    chats_collect(p);
    int unread_chats = 0;
    for (int i = 0; i < p->n_chats; i++) {
        unread_chats += p->chats[i].unread > 0;
    }
    if (unread_chats || p->unread_only) {
        mc_text_fmt(p->text, sizeof(p->text), T(HOME_UNREAD), NUM(unread_chats));
        toggle(p, MC_UI_ROOT, p->text, MC_ICON_BELL, p->unread_only, A_UNREAD_ONLY);
    }
    mc_ui_id_t list = add(p, MC_UI_ROOT, MC_UI_LIST, NULL);
    for (int i = 0; i < p->n_chats; i++) {
        const chat_t *c = &p->chats[i];
        if (p->unread_only && !c->unread) {
            continue;
        }
        char icon[8];
        chat_icon(c, icon);
        snprintf(p->text, sizeof(p->text), "%s%s\n%s", c->name, c->mention ? " @" : "",
                 c->preview[0] ? c->preview : T(HOME_NOMSG));
        mc_ui_id_t id = icon_item(p, list, p->text, icon, A_CHAT, i);
        mc_gate_ui_set_value(p->app, id, c->unread);
    }
    mc_ui_id_t nav = add(p, MC_UI_ROOT, MC_UI_LIST, NULL);
    mc_text_fmt(p->text, sizeof(p->text), T(HOME_CONTACTS), NUM(info.contacts));
    icon_item(p, nav, p->text, MC_ICON_USER, A_CONTACTS, 0);
    icon_item(p, nav, T(HOME_MAP), MC_ICON_GPS, A_MAP, 0);
    icon_item(p, nav, T(HOME_ADD_CHANNEL), MC_ICON_HASHTAG, A_ADD, 0);
    icon_item(p, nav, T(HOME_SEARCH), MC_ICON_SEARCH, A_SEARCH, 0);
    icon_item(p, nav, T(SETTINGS_TITLE), MC_ICON_SETTINGS, A_SETTINGS, 0);
}

/* Small line under a bubble: sender (channels), time, path or state. */
static void caption(page_t *p, const mc_gate_mesh_message_ex_t *x, char *out, size_t size)
{
    const mc_gate_mesh_message_t *m = &x->m;
    bool own = m->state != MC_GATE_MESH_IN, direct = m->channel == MC_GATE_MESH_DIRECT;
    bool post = (x->flags & MC_GATE_MESH_MSGF_ROOM) != 0;
    size_t o = 0;
    out[0] = '\0';
    if (!own && (!direct || post) && m->peer[0]) {
        o += (size_t)snprintf(out + o, size - o, "%s · ", m->peer);
    }
    mc_datetime_t dt;
    if (local_time(p, m->time, &dt) && o < size) {
        o += (size_t)snprintf(out + o, size - o, "%02d:%02d", dt.hour, dt.minute);
    }
    const char *sep = o ? " · " : "";
    if (o >= size) {
        return;
    }
    char tail[48] = "";
    if (m->state == MC_GATE_MESH_DELIVERED) {
        mc_text_copy(tail, sizeof(tail), T(MSG_DELIVERED));
    } else if (m->state == MC_GATE_MESH_FAILED) {
        mc_text_copy(tail, sizeof(tail), T(MSG_FAILED));
    } else if (m->state == MC_GATE_MESH_SENT && direct) {
        if (x->attempt > 1) {
            mc_text_fmt(tail, sizeof(tail), T(MSG_ATTEMPT), NUM(x->attempt), NUM(MC_GATE_MESH_ATTEMPTS));
        } else {
            mc_text_copy(tail, sizeof(tail), T(MSG_SENT));
        }
    } else if (own && x->repeats) {
        mc_text_fmt(tail, sizeof(tail), T(MSG_REPEATED), NUM(x->repeats));
    } else if (!own && x->hops != 0xFF) {
        if (x->hops == 0) {
            mc_text_copy(tail, sizeof(tail), T(MSG_DIRECT));
        } else {
            count_text(tail, sizeof(tail), x->hops, T_HOPS_ONE, T_HOPS_OTHER);
        }
    }
    if (tail[0]) {
        snprintf(out + o, size - o, "%s%s", sep, tail);
    }
}

/* One line for lists (search): sender, time, text. */
static void message_line(page_t *p, const mc_gate_mesh_message_ex_t *x, char *out, size_t size)
{
    const mc_gate_mesh_message_t *m = &x->m;
    char t[16] = "";
    mc_datetime_t dt;
    if (local_time(p, m->time, &dt)) {
        snprintf(t, sizeof(t), " · %02d:%02d", dt.hour, dt.minute);
    }
    const char *who = m->state != MC_GATE_MESH_IN ? T(ME) : m->peer[0] ? m->peer : "?";
    snprintf(out, size, "%s%s\n%s", who, t, m->text);
}

static void show_chat(page_t *p)
{
    bool direct = chat_direct(p), gone = p->chat_channel == MC_GATE_MESH_GONE;
    mc_gate_mesh_channel_t ch = {0};
    if (!direct && !gone) {
        if (mc_gate_mesh_channel(p->app, p->chat_channel, &ch) != MC_OK) {
            show(p, S_HOME); /* the channel is gone */
            return;
        }
        snprintf(p->chat_name, sizeof(p->chat_name), "%s", channel_title(p->chat_channel, ch.name));
    }

    /* Head: who or what this chat is; a tap opens its details. */
    char sub[64], icon[8];
    chat_t self = {.channel = p->chat_channel};
    snprintf(self.name, sizeof(self.name), "%s", p->chat_name);
    chat_icon(&self, icon);
    if (direct) {
        if (mc_gate_mesh_contact_info(p->app, p->chat_key, &p->info) != MC_OK) {
            mc_text_copy(sub, sizeof(sub), T(CHAT_SUB_GONE));
        } else if (p->info.type == 3) {
            mc_gate_mesh_session_t ss;
            mc_text_copy(sub, sizeof(sub),
                         mc_gate_mesh_session(p->app, p->chat_key, &ss) == MC_OK ? T(CHAT_SUB_ROOM_IN)
                                                                                  : T(CHAT_SUB_ROOM_OUT));
        } else {
            char path[24];
            path_text(path, sizeof(path), p->info.path_len);
            mc_text_fmt(sub, sizeof(sub), T(CHAT_SUB_DETAILS), path);
        }
    } else if (gone) {
        mc_text_copy(sub, sizeof(sub), T(CHAT_SUB_REMOVED));
    } else {
        mc_text_copy(sub, sizeof(sub), p->chat_channel == 0 ? T(CHAT_SUB_PUBLIC) : T(CHAT_SUB_CHANNEL));
    }
    mc_ui_id_t head = add(p, MC_UI_ROOT, MC_UI_LIST, NULL);
    snprintf(p->text, sizeof(p->text), "%s\n%s", p->chat_name, sub);
    icon_item(p, head, p->text, icon, gone ? A_NONE : A_CHAT_INFO, 0);
    hint(p);

    /* indices of this chat's messages, newest first */
    uint32_t idx[CHAT_PAGE + 1];
    int n = 0, skip = p->older * CHAT_PAGE;
    for (uint32_t i = 0; n <= CHAT_PAGE && mc_gate_mesh_message_ex(p->app, i, &p->msg) == MC_OK; i++) {
        if (in_chat(p, &p->msg.m) && !is_cli(&p->msg) && skip-- <= 0) {
            idx[n++] = i;
        }
    }
    bool more = n > CHAT_PAGE;
    n = more ? CHAT_PAGE : n;
    if (more) {
        on_tap(p, add(p, MC_UI_ROOT, MC_UI_BUTTON, T(CHAT_OLDER)), A_OLDER, 1);
    }
    if (n == 0) {
        add(p, MC_UI_ROOT, MC_UI_TEXT, T(CHAT_EMPTY));
    }
    mc_datetime_t prev = {0}, dt, now;
    bool have_now = mc_gate_time_local(p->app, &now) == MC_OK, unread_mark = false;
    for (int k = n - 1; k >= 0; k--) {
        if (mc_gate_mesh_message_ex(p->app, idx[k], &p->msg) != MC_OK) {
            continue;
        }
        if (local_time(p, p->msg.m.time, &dt) && !same_day(&dt, &prev)) {
            if (have_now && same_day(&dt, &now)) {
                mc_text_copy(p->text, sizeof(p->text), T(TIME_TODAY));
            } else {
                mc_text_fmt(p->text, sizeof(p->text), T(TIME_DAY_LONG), text(DAYS_LONG[dt.weekday % 7]),
                            NUM(dt.day), NUM(dt.month));
            }
            add(p, MC_UI_ROOT, MC_UI_DIVIDER, p->text);
            prev = dt;
        }
        if ((p->msg.flags & MC_GATE_MESH_MSGF_UNREAD) && !unread_mark) {
            add(p, MC_UI_ROOT, MC_UI_DIVIDER, T(CHAT_UNREAD));
            unread_mark = true;
        }
        char cap[96];
        caption(p, &p->msg, cap, sizeof(cap));
        snprintf(p->text, sizeof(p->text), "%s%s%s%s", (p->msg.flags & MC_GATE_MESH_MSGF_MENTION) ? "@ " : "",
                 p->msg.m.text, cap[0] ? "\n" : "", cap);
        mc_ui_id_t b = add(p, MC_UI_ROOT, MC_UI_BUBBLE, p->text);
        mc_gate_ui_set_value(p->app, b, p->msg.m.state != MC_GATE_MESH_IN);
        on_tap(p, b, A_MESSAGE, (int32_t)p->msg.m.seq);
    }
    if (p->older) {
        on_tap(p, add(p, MC_UI_ROOT, MC_UI_BUTTON, T(CHAT_NEWER)), A_OLDER, -1);
    }
    if (!gone) {
        if (p->n_quick) {
            char chips[QUICK_MAX * (QUICK_LEN + 1)] = "";
            for (int i = 0; i < p->n_quick; i++) {
                size_t o = strlen(chips);
                snprintf(chips + o, sizeof(chips) - o, "%s%s", i ? "|" : "", p->quick[i]);
            }
            on_tap(p, add(p, MC_UI_ROOT, MC_UI_CHIPS, chips), A_QUICK_PICK, -1);
        }
        p->input = add(p, MC_UI_ROOT, MC_UI_TEXTAREA, direct ? T(CHAT_INPUT) : T(CHAT_INPUT_CHANNEL));
        if (p->reply[0]) {
            mc_gate_ui_set_text(p->app, p->input, p->reply);
            p->reply[0] = '\0';
        } else {
            draft_load(p, p->compose, sizeof(p->compose));
            if (p->compose[0]) {
                mc_gate_ui_set_text(p->app, p->input, p->compose);
            }
        }
    }
    mc_ui_id_t menu = add(p, MC_UI_ROOT, MC_UI_LIST, NULL);
    if (gone) {
        icon_item(p, menu, T(CHAT_CLEAR), MC_ICON_TRASH, A_CLEAR, 0);
    }
    item(p, menu, T(NAV_CHATS), A_BACK, 0);
    /* what is on screen now counts as read */
    mc_gate_mesh_mark_read(p->app, p->chat_channel, p->chat_key);
}

static bool find_message(page_t *p, uint32_t seq)
{
    for (uint32_t i = 0; mc_gate_mesh_message_ex(p->app, i, &p->msg) == MC_OK; i++) {
        if (p->msg.m.seq == seq) {
            return true;
        }
    }
    return false;
}

static void show_message(page_t *p)
{
    if (!find_message(p, p->msg_seq)) {
        show(p, S_CHAT);
        return;
    }
    const mc_gate_mesh_message_ex_t *x = &p->msg;
    const mc_gate_mesh_message_t *m = &x->m;
    bool own = m->state != MC_GATE_MESH_IN, direct = m->channel == MC_GATE_MESH_DIRECT;
    add(p, MC_UI_ROOT, MC_UI_HEADING, own ? T(MSG_OWN) : m->peer[0] ? m->peer : T(MSG_TITLE));
    mc_ui_id_t b = add(p, MC_UI_ROOT, MC_UI_BUBBLE, m->text);
    mc_gate_ui_set_value(p->app, b, own);
    hint(p);
    char t[32];
    when(p, m->time, t, sizeof(t));
    if (!own) {
        char hops[32], snr[16];
        if (x->hops == 0) {
            mc_text_copy(hops, sizeof(hops), T(MSG_RECV_DIRECT));
        } else {
            path_text(hops, sizeof(hops), x->hops);
        }
        int snr10 = x->snr_x4 * 10 / 4;
        snprintf(snr, sizeof(snr), "%d%s%d", snr10 / 10, T(DECIMAL), (snr10 < 0 ? -snr10 : snr10) % 10);
        mc_text_fmt(p->text, sizeof(p->text), T(MSG_RECEIVED), t, hops, snr);
    } else if (direct) {
        if (m->state == MC_GATE_MESH_DELIVERED) {
            mc_text_fmt(p->text, sizeof(p->text), T(MSG_DELIVERED_AT), t, NUM(x->attempt));
        } else if (m->state == MC_GATE_MESH_FAILED) {
            mc_text_fmt(p->text, sizeof(p->text), T(MSG_FAILED_AFTER), t, NUM(x->attempt));
        } else {
            mc_text_fmt(p->text, sizeof(p->text), T(MSG_WAITING), t, NUM(x->attempt), NUM(MC_GATE_MESH_ATTEMPTS));
        }
    } else if (x->repeats) {
        mc_text_fmt(p->text, sizeof(p->text), T(MSG_HEARD_REPEATED), t, NUM(x->repeats));
    } else {
        mc_text_fmt(p->text, sizeof(p->text), T(MSG_HEARD_NONE), t);
    }
    mc_ui_id_t card = add(p, MC_UI_ROOT, MC_UI_CARD, NULL);
    add(p, card, MC_UI_TEXT, p->text);
    mc_ui_id_t list = add(p, MC_UI_ROOT, MC_UI_LIST, NULL);
    if (!own && m->channel != MC_GATE_MESH_GONE) {
        icon_item(p, list, direct ? T(MSG_REPLY) : T(MSG_REPLY_MENTION), MC_ICON_COMMENT, A_REPLY, 0);
    }
    if (own && m->channel != MC_GATE_MESH_GONE && (!direct || m->state != MC_GATE_MESH_DELIVERED)) {
        icon_item(p, list, T(MSG_RESEND), MC_ICON_REFRESH, A_RESEND, 0);
    }
    if (!own && !direct && m->peer[0]) {
        mc_text_fmt(p->text, sizeof(p->text), T(MSG_BLOCK), m->peer);
        icon_item(p, list, p->text, MC_ICON_LOCK, A_BLOCK, 0);
    }
    icon_item(p, list, T(MSG_DELETE), MC_ICON_TRASH, A_DELETE, 0);
    item(p, list, T(NAV_BACK), A_BACK, 0);
}

static bool contact_matches(const page_t *p, const mc_gate_mesh_contact_info_t *c)
{
    switch (p->filter) {
    case F_FAVOURITES:
        if (!(c->flags & MC_GATE_MESH_CF_FAVOURITE)) {
            return false;
        }
        break;
    case F_CHAT:
    case F_REPEATER:
    case F_ROOM:
    case F_SENSOR:
        if (c->type != p->filter - F_CHAT + 1) {
            return false;
        }
        break;
    default:
        break;
    }
    return contains(c->name, p->contact_query);
}

static void show_contacts(page_t *p)
{
    mc_gate_mesh_info_t info = {0};
    mc_gate_mesh_info(p->app, &info);
    mc_text_fmt(p->text, sizeof(p->text), T(CONTACTS_TITLE), NUM(info.contacts));
    add(p, MC_UI_ROOT, MC_UI_HEADING, p->text);
    hint(p);
    mc_ui_id_t opts = add(p, MC_UI_ROOT, MC_UI_LIST, NULL);
    mc_text_fmt(p->text, sizeof(p->text), T(CONTACTS_FILTER), text(FILTER_NAMES[p->filter % F_COUNT_]));
    icon_item(p, opts, p->text, MC_ICON_SLIDERS, A_FILTER, 0);
    icon_item(p, opts, p->sort_by_name ? T(CONTACTS_SORT_NAME) : T(CONTACTS_SORT_HEARD), MC_ICON_LIST, A_SORT, 0);
    icon_item(p, opts, T(CONTACTS_ADD), MC_ICON_USER, A_NEW_CONTACT, 0);
    input(p, MC_UI_ROOT, p->contact_query[0] ? p->contact_query : T(CONTACTS_SEARCH));

    /* matching contacts, then sorted */
    typedef struct {
        uint8_t key[MC_GATE_MESH_KEY_LEN];
        char name[32];
        uint32_t heard;
        bool fav;
    } row_t;
    row_t rows[MAX_CONTACTS_SHOWN];
    int n = 0, total = 0;
    for (uint32_t i = 0; i < info.contacts; i++) {
        mc_gate_mesh_contact_t c;
        if (mc_gate_mesh_contact(p->app, i, &c) != MC_OK ||
            mc_gate_mesh_contact_info(p->app, c.key, &p->info) != MC_OK || !contact_matches(p, &p->info)) {
            continue;
        }
        total++;
        if (n < MAX_CONTACTS_SHOWN) {
            memcpy(rows[n].key, c.key, MC_GATE_MESH_KEY_LEN);
            snprintf(rows[n].name, sizeof(rows[n].name), "%s", c.name);
            rows[n].heard = p->info.heard;
            rows[n].fav = (p->info.flags & MC_GATE_MESH_CF_FAVOURITE) != 0;
            n++;
        }
    }
    for (int i = 1; i < n; i++) {
        for (int j = i; j > 0; j--) {
            const row_t *a = &rows[j - 1], *b = &rows[j];
            bool swap = a->fav != b->fav ? b->fav
                        : p->sort_by_name ? strcmp(a->name, b->name) > 0
                                          : a->heard < b->heard;
            if (!swap) {
                break;
            }
            row_t t = rows[j];
            rows[j] = rows[j - 1];
            rows[j - 1] = t;
        }
    }
    mc_ui_id_t list = add(p, MC_UI_ROOT, MC_UI_LIST, NULL);
    for (int i = 0; i < n; i++) {
        if (mc_gate_mesh_contact_info(p->app, rows[i].key, &p->info) != MC_OK) {
            continue;
        }
        char hops[24], t[32], icon[8];
        path_text(hops, sizeof(hops), p->info.path_len);
        when(p, p->info.heard, t, sizeof(t));
        mc_text_fmt(p->text, sizeof(p->text), rows[i].fav ? T(CONTACTS_ROW_FAV) : T(CONTACTS_ROW), p->info.name,
                    type_name(p->info.type), hops, p->info.heard ? t : T(CONTACTS_NEVER));
        memcpy(p->keys[i], rows[i].key, MC_GATE_MESH_KEY_LEN);
        initials(p->info.name, icon);
        icon_item(p, list, p->text, icon, A_CONTACT, i);
    }
    if (total > n) {
        mc_text_fmt(p->text, sizeof(p->text), T(CONTACTS_MORE), NUM(total - n));
        add(p, MC_UI_ROOT, MC_UI_TEXT, p->text);
    } else if (total == 0) {
        add(p, MC_UI_ROOT, MC_UI_TEXT,
            info.contacts ? T(CONTACTS_NO_MATCH) : T(CONTACTS_NONE));
    }
    mc_ui_id_t menu = add(p, MC_UI_ROOT, MC_UI_LIST, NULL);
    item(p, menu, T(NAV_CHATS), A_BACK, 0);
}

/* ---- links, keys, positions ------------------------------------------------- */

static int hexval(char c)
{
    return c >= '0' && c <= '9' ? c - '0' : c >= 'a' && c <= 'f' ? c - 'a' + 10 : c >= 'A' && c <= 'F' ? c - 'A' + 10 : -1;
}

/* Exactly @p n bytes from hex digits (spaces between them are fine). */
static bool parse_hex(const char *s, uint8_t *out, size_t n)
{
    size_t i = 0;
    while (*s) {
        if (*s == ' ') {
            s++;
            continue;
        }
        if (i >= n || hexval(s[0]) < 0 || hexval(s[1]) < 0) {
            return false;
        }
        out[i++] = (uint8_t)(hexval(s[0]) << 4 | hexval(s[1]));
        s += 2;
    }
    return i == n;
}

/* A path by hand: "A1 7F", "A1 → 7F", "A1,7F" or "direkt"/"direct"; -1 if it is none. */
static int parse_path(const char *s, uint8_t out[MC_GATE_MESH_PROBE_HOPS])
{
    char w[8];
    copy(w, sizeof(w), s);
    for (char *c = w; *c; c++) {
        *c = lower(*c);
    }
    if (strcmp(w, "direkt") == 0 || strcmp(w, "direct") == 0) { /* either language */
        return 0;
    }
    int n = 0;
    while (*s) {
        if (hexval(*s) < 0) { /* separators */
            s++;
            continue;
        }
        if (n >= MC_GATE_MESH_PROBE_HOPS || hexval(s[1]) < 0 || (s[2] && hexval(s[2]) >= 0)) {
            return -1; /* one byte per hop */
        }
        out[n++] = (uint8_t)(hexval(s[0]) << 4 | hexval(s[1]));
        s += 2;
    }
    return n ? n : -1;
}

static void url_encode(char *out, size_t size, const char *s)
{
    size_t o = 0;
    for (const unsigned char *c = (const unsigned char *)s; *c && o + 4 < size; c++) {
        if ((*c >= 'A' && *c <= 'Z') || (*c >= 'a' && *c <= 'z') || (*c >= '0' && *c <= '9') || *c == '-' ||
            *c == '_' || *c == '.') {
            out[o++] = (char)*c;
        } else {
            o += (size_t)snprintf(out + o, size - o, "%%%02X", *c);
        }
    }
    out[o] = '\0';
}

/* Value of @p key in the query of @p url, percent-decoded; false if missing. */
static bool query_param(const char *url, const char *key, char *out, size_t size)
{
    size_t kn = strlen(key);
    for (const char *q = strchr(url, '?'); q; q = strchr(q, '&')) {
        q++;
        if (strncmp(q, key, kn) != 0 || q[kn] != '=') {
            continue;
        }
        size_t o = 0;
        for (const char *v = q + kn + 1; *v && *v != '&' && o + 1 < size;) {
            if (*v == '%' && hexval(v[1]) >= 0 && hexval(v[2]) >= 0) {
                out[o++] = (char)(hexval(v[1]) << 4 | hexval(v[2]));
                v += 3;
            } else {
                out[o++] = *v == '+' ? ' ' : *v;
                v++;
            }
        }
        out[o] = '\0';
        return true;
    }
    return false;
}

static const char B64[] = "ABCDEFGHIJKLMNOPQRSTUVWXYZabcdefghijklmnopqrstuvwxyz0123456789+/";

static void b64_encode(const uint8_t *in, size_t n, char *out)
{
    size_t o = 0;
    for (size_t i = 0; i < n; i += 3) {
        uint32_t v = (uint32_t)in[i] << 16 | (i + 1 < n ? (uint32_t)in[i + 1] << 8 : 0) | (i + 2 < n ? in[i + 2] : 0);
        out[o++] = B64[v >> 18 & 63];
        out[o++] = B64[v >> 12 & 63];
        out[o++] = i + 1 < n ? B64[v >> 6 & 63] : '=';
        out[o++] = i + 2 < n ? B64[v & 63] : '=';
    }
    out[o] = '\0';
}

/* Bytes decoded, -1 if it is not base64 or longer than @p max. */
static int b64_decode(const char *in, uint8_t *out, size_t max)
{
    uint32_t v = 0;
    int bits = 0;
    size_t n = 0;
    for (; *in && *in != '='; in++) {
        const char *c = strchr(B64, *in);
        if (!c) {
            return -1;
        }
        v = v << 6 | (uint32_t)(c - B64);
        bits += 6;
        if (bits >= 8) {
            bits -= 8;
            if (n >= max) {
                return -1;
            }
            out[n++] = (uint8_t)(v >> bits);
        }
    }
    return (int)n;
}

/* "meshcore://contact/add?name=…&public_key=…&type=…" as the MeshCore apps share it. */
static void contact_link(char *out, size_t size, const char *name, const uint8_t pub[32], uint8_t type)
{
    char enc[3 * 32 + 1], k[65];
    url_encode(enc, sizeof(enc), name);
    hex(k, pub, 32);
    snprintf(out, size, "meshcore://contact/add?name=%s&public_key=%s&type=%u", enc, k, type);
}

/* "meshcore://channel/add?name=…&secret=…" (the key in hex); false if the key is broken. */
static bool channel_link(char *out, size_t size, const mc_gate_mesh_channel_t *ch)
{
    uint8_t secret[32];
    int n = b64_decode(ch->psk, secret, sizeof(secret));
    if (n != 16 && n != 32) {
        return false;
    }
    char enc[3 * 32 + 1], k[65];
    url_encode(enc, sizeof(enc), ch->name);
    hex(k, secret, (size_t)n);
    snprintf(out, size, "meshcore://channel/add?name=%s&secret=%s", enc, k);
    return true;
}

typedef enum { L_NONE, L_CONTACT, L_CHANNEL } link_kind_t;

/* Adds the contact or channel of a MeshCore link; L_NONE if it is not one.
 * A contact's key goes to p->contact_key, a channel's slot to @p slot. */
static link_kind_t import_link(page_t *p, const char *t, mc_err_t *err, uint32_t *slot)
{
    char name[96], val[80], nm[32];
    *err = MC_ERR_INVALID_ARG;
    if (strncmp(t, "meshcore://contact/add?", 23) == 0) {
        uint8_t pub[32];
        uint32_t type = 1;
        if (query_param(t, "type", val, sizeof(val))) {
            type = val[0] >= '1' && val[0] <= '4' && !val[1] ? (uint32_t)(val[0] - '0') : 0;
        }
        if (query_param(t, "name", name, sizeof(name)) && query_param(t, "public_key", val, sizeof(val)) &&
            parse_hex(val, pub, sizeof(pub)) && type) {
            copy(nm, sizeof(nm), name);
            *err = mc_gate_mesh_contact_add(p->app, pub, nm, type);
            memcpy(p->contact_key, pub, MC_GATE_MESH_KEY_LEN);
        }
        return L_CONTACT;
    }
    if (strncmp(t, "meshcore://channel/add?", 23) == 0) {
        uint8_t secret[32];
        char psk[48];
        if (query_param(t, "name", name, sizeof(name)) && query_param(t, "secret", val, sizeof(val))) {
            size_t bytes = strlen(val) / 2;
            if ((bytes == 16 || bytes == 32) && parse_hex(val, secret, bytes)) {
                b64_encode(secret, bytes, psk);
                copy(nm, sizeof(nm), name);
                *err = mc_gate_mesh_channel_add(p->app, nm, psk, slot);
            }
        }
        return L_CHANNEL;
    }
    return L_NONE;
}

/* Reads the links in clipboard.txt (one per line) and adds them. */
static void import_clipboard(page_t *p)
{
    size_t got = 0;
    mc_err_t err = mc_gate_fs_read(p->app, MC_FS_AREA_DATA, CLIPBOARD, 0, p->clip, CLIP_MAX, &got);
    if (err != MC_OK) {
        p->hint = err == MC_ERR_NOT_SUPPORTED ? T(IMPORT_NOCARD) : T(IMPORT_NOFILE);
        return;
    }
    p->clip[got] = '\0';
    int contacts = 0, channels = 0, failed = 0;
    for (char *line = p->clip; line && *line;) {
        char *next = strchr(line, '\n');
        if (next) {
            *next++ = '\0';
        }
        size_t n = strlen(line);
        while (n && (line[n - 1] == '\r' || line[n - 1] == ' ')) {
            line[--n] = '\0';
        }
        while (*line == ' ') {
            line++;
        }
        uint32_t slot = 0;
        link_kind_t k = *line ? import_link(p, line, &err, &slot) : L_NONE;
        if (k != L_NONE && err == MC_OK) {
            contacts += k == L_CONTACT;
            channels += k == L_CHANNEL;
        } else if (k != L_NONE) {
            failed++;
        }
        line = next;
    }
    mc_text_fmt(p->hint_buf, sizeof(p->hint_buf), T(IMPORT_LOADED), NUM(contacts), NUM(channels),
                failed ? T(IMPORT_LOADED_FAILED) : ".");
    p->hint = p->hint_buf;
}

/* Millionths of a degree as "52.520008". */
static void coord(char *out, size_t size, int32_t e6)
{
    long a = e6 < 0 ? -(long)e6 : e6;
    snprintf(out, size, "%s%ld.%06ld", e6 < 0 ? "-" : "", a / 1000000, a % 1000000);
}

/* One coordinate of "52.52, 13.405" (decimal point); moves @p sp past it. */
static bool parse_coord(const char **sp, int32_t limit, int32_t *out)
{
    const char *s = *sp;
    while (*s == ' ' || *s == ',' || *s == ';') {
        s++;
    }
    bool neg = *s == '-';
    if (*s == '-' || *s == '+') {
        s++;
    }
    if (*s < '0' || *s > '9') {
        return false;
    }
    int64_t v = 0;
    for (; *s >= '0' && *s <= '9'; s++) {
        v = v * 10 + (*s - '0');
        if (v > 180) {
            return false;
        }
    }
    v *= 1000000;
    if (*s == '.') {
        int64_t f = 100000;
        for (s++; *s >= '0' && *s <= '9'; s++) {
            v += (*s - '0') * f;
            f /= 10;
        }
    }
    if (v > limit) {
        return false;
    }
    *out = (int32_t)(neg ? -v : v);
    *sp = s;
    return true;
}

/* Tenths of a dB as "7,5" (SNR comes in quarters). */
static void snr_text(char *out, size_t size, int8_t x4)
{
    int t = x4 * 10 / 4;
    snprintf(out, size, "%s%d%s%d", t < 0 ? "-" : "", (t < 0 ? -t : t) / 10, T(DECIMAL), (t < 0 ? -t : t) % 10);
}

/* The link the screen shares: own contact, a contact or a channel. */
static bool share_link(page_t *p, char *out, size_t size)
{
    mc_gate_mesh_info_t info;
    mc_gate_mesh_channel_t ch;
    uint8_t pub[32];
    switch (p->screen) {
    case S_SETTINGS:
        if (mc_gate_mesh_info(p->app, &info) != MC_OK || mc_gate_mesh_self_pub(p->app, pub) != MC_OK) {
            return false;
        }
        contact_link(out, size, info.name, pub, 1);
        return true;
    case S_CONTACT:
        if (mc_gate_mesh_contact_info(p->app, p->contact_key, &p->info) != MC_OK) {
            return false;
        }
        contact_link(out, size, p->info.name, p->info.pub, p->info.type);
        return true;
    case S_CHANNEL:
        return mc_gate_mesh_channel(p->app, p->chat_channel, &ch) == MC_OK && channel_link(out, size, &ch);
    default:
        return false;
    }
}

/* QR code and link to share, and copying it to the card. */
static void share_card(page_t *p, const char *title)
{
    if (!share_link(p, p->link, sizeof(p->link))) {
        return;
    }
    mc_ui_id_t card = add(p, MC_UI_ROOT, MC_UI_CARD, NULL);
    add(p, card, MC_UI_DIVIDER, title);
    add(p, card, MC_UI_QR, p->link);
    add(p, card, MC_UI_TEXT, T(SHARE_HINT));
    add(p, card, MC_UI_TEXT, p->link);
    mc_ui_id_t list = add(p, MC_UI_ROOT, MC_UI_LIST, NULL);
    icon_item(p, list, T(SHARE_COPY), MC_ICON_FILE, A_COPY, 0);
}

/* State of the probe as the page shows it, to notice when it changes. */
static uint8_t probe_state(page_t *p)
{
    mc_gate_mesh_probe_t r;
    return p->probing && mc_gate_mesh_probe(p->app, &r) == MC_OK ? r.state : 0;
}

/* Result of the last ping or trace of the open contact. */
static void probe_card(page_t *p)
{
    mc_gate_mesh_probe_t r;
    p->probe_seen = probe_state(p);
    if (!p->probing || mc_gate_mesh_probe(p->app, &r) != MC_OK || r.kind == MC_GATE_MESH_PROBE_NONE ||
        memcmp(r.key, p->contact_key, MC_GATE_MESH_KEY_LEN) != 0) {
        return;
    }
    bool ping = r.kind == MC_GATE_MESH_PROBE_PING;
    mc_ui_id_t card = add(p, MC_UI_ROOT, MC_UI_CARD, NULL);
    add(p, card, MC_UI_DIVIDER, ping ? T(PROBE_PING) : T(PROBE_TRACE));
    if (r.state == MC_GATE_MESH_PROBE_WAITING) {
        add(p, card, MC_UI_TEXT, T(WAITING));
        return;
    }
    if (r.state == MC_GATE_MESH_PROBE_NO_ANSWER) {
        add(p, card, MC_UI_TEXT,
            ping ? T(PROBE_NOANSWER_PING) : T(PROBE_NOANSWER_TRACE));
        return;
    }
    char rtt[16], line[96];
    snprintf(rtt, sizeof(rtt), "%u%s%u", (unsigned)(r.rtt_ms / 1000), T(DECIMAL), (unsigned)(r.rtt_ms % 1000 / 100));
    size_t o = mc_text_fmt(p->text, sizeof(p->text), T(PROBE_RTT), rtt);
    if (ping) {
        if (r.out_hops == 0 && r.back_hops == 0) {
            o += (size_t)snprintf(p->text + o, sizeof(p->text) - o, "\n%s", T(PROBE_DIRECT));
        } else {
            char out_hops[32];
            hops_text(out_hops, sizeof(out_hops), r.out_hops);
            mc_text_fmt(line, sizeof(line), T(PROBE_HOPS), out_hops, NUM(r.back_hops));
            o += (size_t)snprintf(p->text + o, sizeof(p->text) - o, "\n%s", line);
        }
        if (r.battery_mv) {
            char volts[16];
            snprintf(volts, sizeof(volts), "%u%s%02u", r.battery_mv / 1000, T(DECIMAL), r.battery_mv % 1000 / 10);
            mc_text_fmt(line, sizeof(line), T(PROBE_BATTERY), volts);
            snprintf(p->text + o, sizeof(p->text) - o, "\n%s", line);
        }
    } else {
        char snr[12];
        for (unsigned i = 0; i < r.n && i < MC_GATE_MESH_PROBE_HOPS && o < sizeof(p->text); i++) {
            snr_text(snr, sizeof(snr), r.snr_x4[i]);
            char hash[8];
            snprintf(hash, sizeof(hash), "%02X", r.hash[i]);
            mc_text_fmt(line, sizeof(line), T(PROBE_HOP), hash, snr);
            o += (size_t)snprintf(p->text + o, sizeof(p->text) - o, "\n%s", line);
        }
        snr_text(snr, sizeof(snr), r.snr_x4[r.n < MC_GATE_MESH_PROBE_HOPS ? r.n : MC_GATE_MESH_PROBE_HOPS]);
        if (o < sizeof(p->text)) {
            mc_text_fmt(line, sizeof(line), T(PROBE_BACK), snr);
            snprintf(p->text + o, sizeof(p->text) - o, "\n%s", line);
        }
    }
    add(p, card, MC_UI_TEXT, p->text);
}


static void show_contact(page_t *p)
{
    if (mc_gate_mesh_contact_info(p->app, p->contact_key, &p->info) != MC_OK) {
        p->hint = T(CONTACT_GONE);
        show(p, S_CONTACTS);
        return;
    }
    const mc_gate_mesh_contact_info_t *c = &p->info;
    add(p, MC_UI_ROOT, MC_UI_HEADING, c->name);
    hint(p);
    char path[3 * 64 + 80] = "", t[32];
    if (c->path_len == 0xFF) {
        mc_text_copy(path, sizeof(path), T(CONTACT_PATH_UNKNOWN));
    } else if (c->path_len == 0) {
        mc_text_copy(path, sizeof(path), T(CONTACT_PATH_DIRECT));
    } else {
        char via[3 * 64 + 40], count[32];
        size_t o = 0;
        via[0] = '\0';
        for (unsigned h = 0; h < c->path_len && o + 12 < sizeof(via); h++) {
            char b[2 * 4 + 1];
            unsigned sz = c->hash_size > 4 ? 4 : c->hash_size;
            if ((h + 1) * sz > sizeof(c->path)) {
                break;
            }
            hex(b, c->path + h * sz, sz);
            o += (size_t)snprintf(via + o, sizeof(via) - o, "%s%s", h ? " → " : "", b);
        }
        hops_text(count, sizeof(count), c->path_len);
        mc_text_fmt(path, sizeof(path), T(CONTACT_PATH_VIA), count, via);
    }
    when(p, c->heard, t, sizeof(t));
    char pos[48];
    if (c->lat_e6 || c->lon_e6) {
        snprintf(pos, sizeof(pos), "%s%ld.%06ld, %s%ld.%06ld", c->lat_e6 < 0 ? "-" : "",
                 (long)(c->lat_e6 < 0 ? -c->lat_e6 : c->lat_e6) / 1000000,
                 (long)(c->lat_e6 < 0 ? -c->lat_e6 : c->lat_e6) % 1000000, c->lon_e6 < 0 ? "-" : "",
                 (long)(c->lon_e6 < 0 ? -c->lon_e6 : c->lon_e6) / 1000000,
                 (long)(c->lon_e6 < 0 ? -c->lon_e6 : c->lon_e6) % 1000000);
    } else {
        mc_text_copy(pos, sizeof(pos), T(CONTACT_NOPOS));
    }
    char k1[33], k2[33];
    hex(k1, c->pub, 16);
    hex(k2, c->pub + 16, 16);
    mc_ui_id_t card = add(p, MC_UI_ROOT, MC_UI_CARD, NULL);
    mc_text_fmt(p->text, sizeof(p->text), T(CONTACT_INFO), type_name(c->type), c->heard ? t : T(CONTACT_NEVER), path,
                pos);
    add(p, card, MC_UI_TEXT, p->text);
    add(p, card, MC_UI_DIVIDER, T(CONTACT_KEY));
    snprintf(p->text, sizeof(p->text), "%s\n%s", k1, k2);
    add(p, card, MC_UI_TEXT, p->text);
    mc_ui_id_t sw = add(p, MC_UI_ROOT, MC_UI_CARD, NULL);
    toggle(p, sw, T(CONTACT_FAVOURITE), MC_ICON_STAR, (c->flags & MC_GATE_MESH_CF_FAVOURITE) != 0, A_FAVOURITE);
    toggle(p, sw, T(CONTACT_MUTE), MC_ICON_MOON, (c->flags & MC_GATE_MESH_CF_MUTED) != 0, A_MUTE);
    if (p->share_shown) {
        share_card(p, T(CONTACT_SHARE_TITLE));
    }

    /* the way there: ping, trace, by hand */
    bool can_trace = c->path_len != 0xFF && c->hash_size == 1 && (c->path_len > 0 || c->type == 2 || c->type == 3);
    uint8_t type = c->type, path_len = c->path_len;
    mc_ui_id_t tools = add(p, MC_UI_ROOT, MC_UI_LIST, NULL);
    icon_item(p, tools, T(CONTACT_PING), MC_ICON_SEARCH, A_PING, 0);
    if (can_trace) {
        icon_item(p, tools, T(CONTACT_TRACE), MC_ICON_TOWER, A_TRACE, 0);
    }
    if (is_server(type)) {
        icon_item(p, tools, T(CONTACT_MANAGE), MC_ICON_SETTINGS, A_REMOTE, 0);
    } else {
        icon_item(p, tools, T(CONTACT_TELEMETRY), MC_ICON_SLIDERS, A_REMOTE, 0);
    }
    probe_card(p);
    input(p, MC_UI_ROOT, T(CONTACT_PATH_INPUT));

    mc_ui_id_t list = add(p, MC_UI_ROOT, MC_UI_LIST, NULL);
    if (type == 1 || type == 3) {
        icon_item(p, list, type == 3 ? T(CONTACT_POSTS) : T(CONTACT_WRITE), MC_ICON_COMMENT, A_WRITE, 0);
    }
    if (path_len != 0xFF) {
        icon_item(p, list, T(CONTACT_RESET_PATH), MC_ICON_REFRESH, A_RESET_PATH, 0);
    }
    if (!p->share_shown) {
        icon_item(p, list, T(CONTACT_SHARE), MC_ICON_SEND, A_SHARE, 0);
    }
    icon_item(p, list, T(CONTACT_FORGET), MC_ICON_TRASH, A_FORGET, 0);
    item(p, list, T(NAV_BACK), A_BACK, 0);
}

static void show_channel(page_t *p)
{
    mc_gate_mesh_channel_t ch;
    mc_gate_mesh_channel_prefs_t prefs = {0};
    if (mc_gate_mesh_channel(p->app, p->chat_channel, &ch) != MC_OK) {
        show(p, S_HOME);
        return;
    }
    mc_gate_mesh_channel_prefs(p->app, p->chat_channel, &prefs);
    add(p, MC_UI_ROOT, MC_UI_HEADING, channel_title(p->chat_channel, ch.name));
    hint(p);
    mc_ui_id_t card = add(p, MC_UI_ROOT, MC_UI_CARD, NULL);
    if (p->chat_channel == 0) {
        add(p, card, MC_UI_TEXT, T(CHANNEL_INFO_PUBLIC));
    } else if (ch.name[0] == '#') {
        add(p, card, MC_UI_TEXT, T(CHANNEL_INFO_OPEN));
    } else {
        add(p, card, MC_UI_TEXT, T(CHANNEL_INFO_PRIVATE));
        add(p, card, MC_UI_TEXT, ch.psk);
    }
    if (p->chat_channel != 0) {
        input(p, card, T(CHANNEL_RENAME));
        if (p->share_shown) {
            share_card(p, T(CHANNEL_SHARE_TITLE));
        } else {
            mc_ui_id_t sh = add(p, MC_UI_ROOT, MC_UI_LIST, NULL);
            icon_item(p, sh, T(CHANNEL_SHARE), MC_ICON_SEND, A_SHARE, 0);
        }
    }

    card = add(p, MC_UI_ROOT, MC_UI_CARD, NULL);
    add(p, card, MC_UI_TEXT, T(CHANNEL_NOTIFY));
    mc_ui_id_t c = add(p, card, MC_UI_CHOICE, T(CHANNEL_NOTIFY_OPTS));
    mc_gate_ui_set_value(p->app, c, prefs.notify);
    on_tap(p, c, A_NOTIFY, 0);
    add(p, card, MC_UI_TEXT, T(CHANNEL_KEEP));
    c = add(p, card, MC_UI_CHOICE, T(CHANNEL_KEEP_OPTS));
    for (size_t k = 0; k < sizeof(KEEP_DAYS) / sizeof(KEEP_DAYS[0]); k++) {
        if (KEEP_DAYS[k] == prefs.keep_days) {
            mc_gate_ui_set_value(p->app, c, (int32_t)k);
        }
    }
    on_tap(p, c, A_KEEP, 0);
    add(p, card, MC_UI_TEXT, T(CHANNEL_SCOPE));
    c = add(p, card, MC_UI_CHOICE, T(CHANNEL_SCOPE_OPTS));
    int how = !prefs.scope[0] && !p->chan_scope_own ? 0 : strcmp(prefs.scope, "*") == 0 ? 1 : 2;
    mc_gate_ui_set_value(p->app, c, how);
    on_tap(p, c, A_CHAN_SCOPE, 0);
    if (how == 2) {
        if (prefs.scope[0]) {
            mc_text_fmt(p->text, sizeof(p->text), T(CHANNEL_SCOPE_OWN), prefs.scope);
            add(p, card, MC_UI_TEXT, p->text);
        }
        p->input3 = add(p, card, MC_UI_INPUT, T(SETTINGS_SCOPE_INPUT));
    } else {
        add(p, card, MC_UI_TEXT, how == 1 ? T(CHANNEL_SCOPE_NONE) : T(CHANNEL_SCOPE_NODE));
    }

    /* participants: senders seen in this channel */
    char names[8][32];
    int n = 0;
    for (uint32_t i = 0; n < 8 && mc_gate_mesh_message_ex(p->app, i, &p->msg) == MC_OK; i++) {
        const mc_gate_mesh_message_t *m = &p->msg.m;
        if (m->channel != p->chat_channel || m->state != MC_GATE_MESH_IN || !m->peer[0]) {
            continue;
        }
        bool dup = false;
        for (int k = 0; k < n && !dup; k++) {
            dup = strcmp(names[k], m->peer) == 0;
        }
        if (!dup) {
            snprintf(names[n++], sizeof(names[0]), "%s", m->peer);
        }
    }
    char heard[8 * 34 + 8] = "";
    size_t o = 0;
    for (int k = 0; k < n && o < sizeof(heard); k++) {
        o += (size_t)snprintf(heard + o, sizeof(heard) - o, "%s%s", k ? ", " : "", names[k]);
    }
    mc_text_fmt(p->text, sizeof(p->text), T(CHANNEL_HEARD_FROM), heard);
    add(p, card, MC_UI_TEXT, n ? p->text : T(CHANNEL_HEARD_NONE));

    char blocked[32];
    mc_ui_id_t bl = 0;
    for (uint32_t i = 0; mc_gate_mesh_blocked(p->app, i, blocked) == MC_OK; i++) {
        if (!bl) {
            add(p, MC_UI_ROOT, MC_UI_TEXT, T(CHANNEL_BLOCKED));
            bl = add(p, MC_UI_ROOT, MC_UI_LIST, NULL);
        }
        icon_item(p, bl, blocked, MC_ICON_LOCK, A_UNBLOCK, (int32_t)i);
    }
    mc_ui_id_t menu = add(p, MC_UI_ROOT, MC_UI_LIST, NULL);
    icon_item(p, menu, T(CHAT_CLEAR), MC_ICON_TRASH, A_CLEAR, 0);
    if (p->chat_channel != 0) {
        icon_item(p, menu, T(CHANNEL_REMOVE), MC_ICON_TRASH, A_REMOVE_CHANNEL, 0);
    }
    item(p, menu, T(NAV_BACK), A_BACK, 0);
}

static void show_settings(page_t *p)
{
    mc_gate_mesh_info_t info = {0};
    mc_gate_mesh_prefs_t prefs = {0};
    mc_gate_mesh_info(p->app, &info);
    mc_gate_mesh_prefs(p->app, &prefs);
    add(p, MC_UI_ROOT, MC_UI_HEADING, T(SETTINGS_TITLE));
    hint(p);
    mc_ui_id_t card = add(p, MC_UI_ROOT, MC_UI_CARD, NULL);
    mc_text_fmt(p->text, sizeof(p->text), T(SETTINGS_NAME), info.name);
    add(p, card, MC_UI_TEXT, p->text);
    input(p, card, T(SETTINGS_RENAME));
    toggle(p, card, T(SETTINGS_NOTIFY_NEW), MC_ICON_BELL, prefs.notify_new_contacts, A_NEW_CONTACTS);

    card = add(p, MC_UI_ROOT, MC_UI_CARD, NULL);
    add(p, card, MC_UI_DIVIDER, T(SETTINGS_POSITION));
    if (prefs.lat_e6 || prefs.lon_e6) {
        char la[16], lo[16];
        coord(la, sizeof(la), prefs.lat_e6);
        coord(lo, sizeof(lo), prefs.lon_e6);
        mc_text_fmt(p->text, sizeof(p->text), T(SETTINGS_POS_OWN), la, lo);
    } else {
        mc_text_copy(p->text, sizeof(p->text), T(SETTINGS_POS_NONE));
    }
    add(p, card, MC_UI_TEXT, p->text);
    p->input2 = add(p, card, MC_UI_INPUT, T(SETTINGS_POS_INPUT));
    toggle(p, card, T(SETTINGS_SHARE_POS), MC_ICON_GPS, prefs.share_position, A_SHARE_POS);
    add(p, card, MC_UI_DIVIDER, T(SETTINGS_ADVERT_AUTO));
    mc_ui_id_t every = add(p, card, MC_UI_CHOICE, T(SETTINGS_ADVERT_HOURS));
    for (size_t k = 0; k < sizeof(ADVERT_HOURS) / sizeof(ADVERT_HOURS[0]); k++) {
        if (ADVERT_HOURS[k] == prefs.advert_hours) {
            mc_gate_ui_set_value(p->app, every, (int32_t)k);
        }
    }
    on_tap(p, every, A_AUTO_ADVERT, 0);

    card = add(p, MC_UI_ROOT, MC_UI_CARD, NULL);
    add(p, card, MC_UI_DIVIDER, T(SETTINGS_SCOPE_TITLE));
    if (prefs.scope[0]) {
        char scope[40];
        snprintf(scope, sizeof(scope), "%s%s", prefs.scope[0] == '#' ? "" : "#", prefs.scope);
        mc_text_fmt(p->text, sizeof(p->text), T(SETTINGS_SCOPE_SET), scope);
    } else {
        mc_text_copy(p->text, sizeof(p->text), T(SETTINGS_SCOPE_NONE));
    }
    add(p, card, MC_UI_TEXT, p->text);
    p->input3 = add(p, card, MC_UI_INPUT, T(SETTINGS_SCOPE_INPUT));
    if (prefs.scope[0]) {
        mc_ui_id_t sc = add(p, card, MC_UI_LIST, NULL);
        icon_item(p, sc, T(SETTINGS_SCOPE_CLEAR), MC_ICON_TRASH, A_SCOPE_CLEAR, 0);
    }

    mc_ui_id_t adv = add(p, MC_UI_ROOT, MC_UI_LIST, NULL);
    icon_item(p, adv, T(SETTINGS_ADVERT_ALL), MC_ICON_TOWER, A_ADVERT, 0);
    icon_item(p, adv, T(SETTINGS_ADVERT_LOCAL), MC_ICON_TOWER, A_ADVERT_LOCAL, 0);
    mc_ui_id_t menu = add(p, MC_UI_ROOT, MC_UI_LIST, NULL);
    icon_item(p, menu, T(SETTINGS_QUICK), MC_ICON_COMMENT, A_EDIT_QUICK, 0);
    icon_item(p, menu, T(SETTINGS_EXPORT), MC_ICON_DOWNLOAD, A_EXPORT, 0);
    mc_text_fmt(p->text, sizeof(p->text), T(SETTINGS_IMPORT), MC_GATE_MESH_EXPORT_FILE);
    icon_item(p, menu, p->text, MC_ICON_FILE, A_IMPORT, 0);
    if (!p->share_shown) {
        icon_item(p, menu, T(SETTINGS_SHARE), MC_ICON_SEND, A_SHARE, 0);
    }
    item(p, menu, T(NAV_CHATS), A_BACK, 0);
    if (p->share_shown) {
        share_card(p, T(SETTINGS_SHARE_TITLE));
    }
    add(p, MC_UI_ROOT, MC_UI_TEXT, T(SETTINGS_RADIO_HINT));
}

static void show_quick(page_t *p)
{
    add(p, MC_UI_ROOT, MC_UI_HEADING, T(QUICK_TITLE));
    hint(p);
    add(p, MC_UI_ROOT, MC_UI_TEXT, T(QUICK_HINT));
    mc_ui_id_t list = add(p, MC_UI_ROOT, MC_UI_LIST, NULL);
    for (int i = 0; i < p->n_quick; i++) {
        icon_item(p, list, p->quick[i], MC_ICON_TRASH, A_QUICK_PICK, i);
    }
    if (p->n_quick < QUICK_MAX) {
        input(p, MC_UI_ROOT, T(QUICK_NEW));
    }
    mc_ui_id_t menu = add(p, MC_UI_ROOT, MC_UI_LIST, NULL);
    item(p, menu, T(NAV_BACK), A_BACK, 0);
}

static void show_search(page_t *p)
{
    add(p, MC_UI_ROOT, MC_UI_HEADING, T(SEARCH_TITLE));
    input(p, MC_UI_ROOT, p->query[0] ? p->query : T(SEARCH_INPUT));
    if (p->query[0]) {
        mc_ui_id_t list = add(p, MC_UI_ROOT, MC_UI_LIST, NULL);
        int hits = 0;
        for (uint32_t i = 0; hits < SEARCH_HITS && mc_gate_mesh_message_ex(p->app, i, &p->msg) == MC_OK; i++) {
            const mc_gate_mesh_message_t *m = &p->msg.m;
            if (!contains(m->text, p->query) && !contains(m->peer, p->query)) {
                continue;
            }
            char line[sizeof(p->text)];
            message_line(p, &p->msg, line, sizeof(line));
            cut(line, 120);
            icon_item(p, list, line, m->channel == MC_GATE_MESH_DIRECT ? MC_ICON_USER : MC_ICON_HASHTAG,
                      A_MESSAGE, (int32_t)m->seq);
            hits++;
        }
        if (!hits) {
            add(p, MC_UI_ROOT, MC_UI_TEXT, T(SEARCH_NONE));
        }
    }
    mc_ui_id_t menu = add(p, MC_UI_ROOT, MC_UI_LIST, NULL);
    item(p, menu, T(NAV_CHATS), A_BACK, 0);
}

static void show_add(page_t *p)
{
    add(p, MC_UI_ROOT, MC_UI_HEADING, T(ADD_TITLE));
    hint(p);
    input(p, MC_UI_ROOT, T(ADD_INPUT));
    mc_ui_id_t card = add(p, MC_UI_ROOT, MC_UI_CARD, NULL);
    add(p, card, MC_UI_TEXT, T(ADD_PUBLIC));
    add(p, card, MC_UI_TEXT, T(ADD_JOIN));
    add(p, card, MC_UI_TEXT, T(ADD_CREATE));
    mc_ui_id_t menu = add(p, MC_UI_ROOT, MC_UI_LIST, NULL);
    icon_item(p, menu, T(ADD_LOAD), MC_ICON_DOWNLOAD, A_CLIPBOARD, 0);
    item(p, menu, T(NAV_CHATS), A_BACK, 0);
}

static void show_new_contact(page_t *p)
{
    add(p, MC_UI_ROOT, MC_UI_HEADING, T(NEWCONTACT_TITLE));
    hint(p);
    mc_ui_id_t card = add(p, MC_UI_ROOT, MC_UI_CARD, NULL);
    input(p, card, p->new_name[0] ? p->new_name : T(NEWCONTACT_NAME));
    p->input2 = add(p, card, MC_UI_INPUT, T(NEWCONTACT_KEY));
    mc_ui_id_t c = add(p, card, MC_UI_CHOICE, T(NEWCONTACT_TYPES));
    mc_gate_ui_set_value(p->app, c, p->new_type);
    on_tap(p, c, A_NEW_TYPE, 0);
    add(p, card, MC_UI_TEXT, T(NEWCONTACT_HINT));
    mc_ui_id_t list = add(p, MC_UI_ROOT, MC_UI_LIST, NULL);
    icon_item(p, list, T(NEWCONTACT_LOAD), MC_ICON_DOWNLOAD, A_CLIPBOARD, 0);
    item(p, list, T(NAV_CONTACTS), A_BACK, 0);
}

/* ---- servers: login, status, telemetry, regions, console --------------------- */

/* @p v / 10^@p dec with the decimal comma (or point): "12,34". */
static void fixed(char *out, size_t size, int32_t v, int dec)
{
    static const int32_t POW10[] = {1, 10, 100, 1000, 10000};
    int d = dec < 0 ? 0 : dec > 4 ? 4 : dec;
    long long a = v < 0 ? -(long long)v : v;
    if (d == 0) {
        snprintf(out, size, "%s%lld", v < 0 ? "-" : "", a);
    } else {
        snprintf(out, size, "%s%lld%s%0*lld", v < 0 ? "-" : "", a / POW10[d], T(DECIMAL), d, a % POW10[d]);
    }
}

/* Cayenne LPP types as MeshCore sensors send them: name, unit, decimals. */
typedef struct {
    uint8_t type;
    uint8_t dec;
    unsigned name; /* text id */
    const char *unit;
} lpp_kind_t;

static const lpp_kind_t LPP_KINDS[] = {
    {0, 0, T_LPP_DIGITAL_IN, ""}, {1, 0, T_LPP_DIGITAL_OUT, ""}, {2, 2, T_LPP_ANALOG_IN, ""},
    {3, 2, T_LPP_ANALOG_OUT, ""}, {100, 0, T_LPP_VALUE, ""},      {101, 0, T_LPP_BRIGHTNESS, " lx"},
    {102, 0, T_LPP_PRESENCE, ""}, {103, 1, T_LPP_TEMPERATURE, " °C"}, {104, 1, T_LPP_HUMIDITY, " %"},
    {113, 3, T_LPP_ACCELERATION, " g"}, {115, 1, T_LPP_PRESSURE, " hPa"}, {116, 2, T_LPP_VOLTAGE, " V"},
    {117, 3, T_LPP_CURRENT, " A"}, {118, 0, T_LPP_FREQUENCY, " Hz"}, {120, 0, T_LPP_PERCENTAGE, " %"},
    {121, 0, T_LPP_ALTITUDE, " m"}, {125, 0, T_LPP_CONCENTRATION, " ppm"}, {128, 0, T_LPP_POWER, " W"},
    {130, 3, T_LPP_DISTANCE, " m"}, {131, 3, T_LPP_ENERGY, " kWh"}, {132, 0, T_LPP_DIRECTION, "°"},
    {133, 0, T_LPP_TIME, ""},     {134, 2, T_LPP_GYRO, " °/s"},  {135, 0, T_LPP_COLOUR, ""},
    {136, 4, T_LPP_POSITION, ""}, {142, 0, T_LPP_SWITCH, ""},
};

static void reading_line(page_t *p, const mc_gate_mesh_reading_t *r, char *out, size_t size)
{
    const lpp_kind_t *k = NULL;
    for (size_t i = 0; i < sizeof(LPP_KINDS) / sizeof(LPP_KINDS[0]); i++) {
        if (LPP_KINDS[i].type == r->type) {
            k = &LPP_KINDS[i];
        }
    }
    char a[24], b[24], c[24];
    size_t o;
    if (!k) {
        o = mc_text_fmt(out, size, T(LPP_UNKNOWN), NUM(r->type), SNUM(r->v[0]));
    } else if (r->type == 136) { /* lat, lon in 0.0001°, alt in 0.01 m */
        fixed(a, sizeof(a), r->v[0], 4);
        fixed(b, sizeof(b), r->v[1], 4);
        o = mc_text_fmt(out, size, T(LPP_POSITION_LINE), a, b);
        if (r->v[2] && o < size) { /* nodes without GPS send no altitude */
            char alt[48];
            fixed(c, sizeof(c), r->v[2], 2);
            mc_text_fmt(alt, sizeof(alt), T(LPP_HEIGHT), c);
            o += (size_t)snprintf(out + o, size - o, " · %s", alt);
        }
    } else if (r->type == 0 || r->type == 1 || r->type == 102 || r->type == 142) {
        o = (size_t)snprintf(out, size, "%s: %s", text(k->name), r->v[0] ? T(LPP_ON) : T(LPP_OFF));
    } else if (r->type == 133) {
        when(p, (uint32_t)r->v[0], a, sizeof(a));
        o = (size_t)snprintf(out, size, "%s: %s", text(k->name), a);
    } else if (r->type == 135) {
        o = mc_text_fmt(out, size, T(LPP_COLOUR_LINE), SNUM(r->v[0]), SNUM(r->v[1]), SNUM(r->v[2]));
    } else if (r->n == 3) {
        fixed(a, sizeof(a), r->v[0], k->dec);
        fixed(b, sizeof(b), r->v[1], k->dec);
        fixed(c, sizeof(c), r->v[2], k->dec);
        o = (size_t)snprintf(out, size, "%s: %s / %s / %s%s", text(k->name), a, b, c, k->unit);
    } else {
        fixed(a, sizeof(a), r->type == 104 ? r->v[0] * 5 : r->v[0], k->dec); /* humidity in 0.5 % */
        o = (size_t)snprintf(out, size, "%s: %s%s", text(k->name), a, k->unit);
    }
    if (r->channel != 1 && o < size) {
        char ch[32];
        mc_text_fmt(ch, sizeof(ch), T(LPP_CHANNEL), NUM(r->channel));
        snprintf(out + o, size - o, " %s", ch);
    }
}

/* "3 T 4 h", "4 h 12 min", "12 min". */
static void duration(char *out, size_t size, uint32_t secs)
{
    uint32_t m = secs / 60, h = m / 60, d = h / 24;
    if (d) {
        mc_text_fmt(out, size, T(DURATION_DAYS), NUM(d), NUM(h % 24));
    } else if (h) {
        mc_text_fmt(out, size, T(DURATION_HOURS), NUM(h), NUM(m % 60));
    } else {
        mc_text_fmt(out, size, T(DURATION_MINUTES), NUM(m));
    }
}

static void status_text(const mc_gate_mesh_status_t *st, uint8_t type, char *out, size_t size)
{
    char v[16], up[24], air[24], snr[12];
    fixed(v, sizeof(v), st->battery_mv / 10, 2);
    duration(up, sizeof(up), st->uptime_secs);
    duration(air, sizeof(air), st->air_secs);
    snr_text(snr, sizeof(snr), (int8_t)(st->last_snr_x4 < -128 ? -128 : st->last_snr_x4 > 127 ? 127 : st->last_snr_x4));
    char line[128];
    size_t o = mc_text_fmt(out, size, T(STATUS_L1), v, up);
    mc_text_fmt(line, sizeof(line), T(STATUS_L2), NUM(st->packets_recv), NUM(st->recv_flood), NUM(st->recv_direct));
    o += (size_t)snprintf(out + o, o < size ? size - o : 0, "\n%s", line);
    mc_text_fmt(line, sizeof(line), T(STATUS_L3), NUM(st->packets_sent), NUM(st->sent_flood), NUM(st->sent_direct),
                air);
    o += (size_t)snprintf(out + o, o < size ? size - o : 0, "\n%s", line);
    mc_text_fmt(line, sizeof(line), T(STATUS_L4), SNUM(st->noise_floor), SNUM(st->last_rssi), snr);
    o += (size_t)snprintf(out + o, o < size ? size - o : 0, "\n%s", line);
    mc_text_fmt(line, sizeof(line), T(STATUS_L5), NUM(st->tx_queue), NUM(st->flood_dups), NUM(st->direct_dups));
    o += (size_t)snprintf(out + o, o < size ? size - o : 0, "\n%s", line);
    if (o >= size) {
        return;
    }
    if (type == 3) {
        mc_text_fmt(line, sizeof(line), T(STATUS_POSTS), NUM(st->posted), NUM(st->pushed));
        snprintf(out + o, size - o, "\n%s", line);
    } else if (st->rx_air_secs || st->recv_errors) {
        duration(air, sizeof(air), st->rx_air_secs);
        mc_text_fmt(line, sizeof(line), T(STATUS_RX), air, NUM(st->recv_errors));
        snprintf(out + o, size - o, "\n%s", line);
    }
}

/* State of the last login or request, if it was started here. */
static uint8_t remote_state(page_t *p)
{
    return p->remote_mine && mc_gate_mesh_remote(p->app, &p->remote) == MC_OK ? p->remote.state : 0;
}

/* Region @p n of the last answer ("*" left out); false past the end. */
static bool region_at(const char *list, int n, char *out, size_t size)
{
    int i = 0;
    for (const char *c = list; *c;) {
        const char *e = strchr(c, ',');
        size_t len = e ? (size_t)(e - c) : strlen(c);
        if (len && !(len == 1 && c[0] == '*')) {
            if (i++ == n) {
                snprintf(out, size, "%.*s", (int)(len < size ? len : size - 1), c);
                return true;
            }
        }
        c += len + (e ? 1 : 0);
    }
    return false;
}

/* A contact's name by its key, else the key in hex. */
static void peer_name(page_t *p, const uint8_t key[MC_GATE_MESH_KEY_LEN], char *out, size_t size)
{
    mc_gate_mesh_contact_info_t ci;
    if (mc_gate_mesh_contact_info(p->app, key, &ci) == MC_OK && ci.name[0]) {
        snprintf(out, size, "%s", ci.name);
        return;
    }
    char h[KEY_HEX];
    hex(h, key, MC_GATE_MESH_KEY_LEN);
    snprintf(out, size, "%s", h);
}

static void remote_card(page_t *p, uint8_t type)
{
    p->remote_seen = remote_state(p);
    mc_gate_mesh_remote_t *r = &p->remote;
    if (!p->remote_mine || mc_gate_mesh_remote(p->app, r) != MC_OK || r->kind == MC_GATE_MESH_REMOTE_NONE ||
        memcmp(r->key, p->contact_key, MC_GATE_MESH_KEY_LEN) != 0) {
        return;
    }
    static const unsigned TITLES[] = {0, T_REMOTE_LOGIN, T_REMOTE_STATUS, T_REMOTE_TELEMETRY, T_REMOTE_REGIONS,
                                      T_REMOTE_ACCESS, T_REMOTE_NEIGHBOURS};
    mc_ui_id_t card = add(p, MC_UI_ROOT, MC_UI_CARD, NULL);
    add(p, card, MC_UI_DIVIDER,
        r->kind > 0 && r->kind < sizeof(TITLES) / sizeof(TITLES[0]) ? text(TITLES[r->kind]) : "");
    switch (r->state) {
    case MC_GATE_MESH_REMOTE_WAITING:
        add(p, card, MC_UI_TEXT, T(WAITING));
        return;
    case MC_GATE_MESH_REMOTE_DENIED:
        add(p, card, MC_UI_TEXT, T(REMOTE_DENIED));
        return;
    case MC_GATE_MESH_REMOTE_NO_ANSWER:
        add(p, card, MC_UI_TEXT,
            r->kind == MC_GATE_MESH_REMOTE_LOGIN ? T(REMOTE_NOANSWER_LOGIN) : T(REMOTE_NOANSWER));
        return;
    default:
        break;
    }
    switch (r->kind) {
    case MC_GATE_MESH_REMOTE_LOGIN:
        mc_text_fmt(p->text, sizeof(p->text), type == 3 ? T(REMOTE_LOGGED_ROOM) : T(REMOTE_LOGGED),
                    r->admin ? T(ROLE_ADMIN) : text(ROLE_NAMES[r->permissions & 3]));
        add(p, card, MC_UI_TEXT, p->text);
        break;
    case MC_GATE_MESH_REMOTE_STATUS:
        status_text(&r->status, type, p->text, sizeof(p->text));
        add(p, card, MC_UI_TEXT, p->text);
        break;
    case MC_GATE_MESH_REMOTE_TELEMETRY:
        if (!r->n) {
            add(p, card, MC_UI_TEXT, T(REMOTE_TELEMETRY_NONE));
        }
        for (unsigned i = 0; i < r->n && i < MC_GATE_MESH_READINGS_MAX; i++) {
            reading_line(p, &r->readings[i], p->text, sizeof(p->text));
            add(p, card, MC_UI_TEXT, p->text);
        }
        break;
    case MC_GATE_MESH_REMOTE_REGIONS: {
        char chips[MC_GATE_MESH_TEXT_MAX + 1] = "", name[32];
        for (int i = 0; region_at(r->text, i, name, sizeof(name)); i++) {
            size_t o = strlen(chips);
            snprintf(chips + o, sizeof(chips) - o, "%s%s", i ? "|" : "", name);
        }
        bool wildcard = strcmp(r->text, "*") == 0 || strncmp(r->text, "*,", 2) == 0 || strstr(r->text, ",*") != NULL;
        if (!chips[0]) {
            add(p, card, MC_UI_TEXT,
                wildcard ? T(REMOTE_REGIONS_ALL) : T(REMOTE_REGIONS_NONE));
            break;
        }
        add(p, card, MC_UI_TEXT, T(REMOTE_REGIONS_LIST));
        on_tap(p, add(p, card, MC_UI_CHIPS, chips), A_REGION_PICK, -1);
        add(p, card, MC_UI_TEXT, wildcard ? T(REMOTE_UNSCOPED_YES) : T(REMOTE_UNSCOPED_NO));
        break;
    }
    case MC_GATE_MESH_REMOTE_ACCESS:
        if (!r->n_peers) {
            add(p, card, MC_UI_TEXT, T(REMOTE_ACCESS_EMPTY));
        }
        for (unsigned i = 0; i < r->n_peers && i < MC_GATE_MESH_PEERS_MAX; i++) {
            char who[40];
            peer_name(p, r->peers[i].key, who, sizeof(who));
            mc_text_fmt(p->text, sizeof(p->text), T(REMOTE_ACCESS_LINE), who,
                        text(ROLE_NAMES[r->peers[i].permissions & 3]));
            add(p, card, MC_UI_TEXT, p->text);
        }
        break;
    case MC_GATE_MESH_REMOTE_NEIGHBOURS:
        if (!r->n_peers) {
            add(p, card, MC_UI_TEXT, T(REMOTE_NEIGHBOURS_NONE));
            break;
        }
        if (r->total > r->n_peers) {
            mc_text_fmt(p->text, sizeof(p->text), T(REMOTE_NEIGHBOURS_SOME), NUM(r->n_peers), NUM(r->total));
            add(p, card, MC_UI_TEXT, p->text);
        }
        for (unsigned i = 0; i < r->n_peers && i < MC_GATE_MESH_PEERS_MAX; i++) {
            char who[40], snr[12], ago[24];
            peer_name(p, r->peers[i].key, who, sizeof(who));
            snr_text(snr, sizeof(snr), r->peers[i].snr_x4);
            duration(ago, sizeof(ago), r->peers[i].heard_secs);
            mc_text_fmt(p->text, sizeof(p->text), T(REMOTE_NEIGHBOUR_LINE), who, snr, ago);
            add(p, card, MC_UI_TEXT, p->text);
        }
        break;
    default:
        break;
    }
}

static void show_remote(page_t *p)
{
    if (mc_gate_mesh_contact_info(p->app, p->contact_key, &p->info) != MC_OK) {
        p->hint = T(CONTACT_GONE);
        show(p, S_CONTACTS);
        return;
    }
    uint8_t type = p->info.type;
    add(p, MC_UI_ROOT, MC_UI_HEADING, p->info.name);
    hint(p);
    mc_gate_mesh_session_t ss;
    bool in = is_server(type) && mc_gate_mesh_session(p->app, p->contact_key, &ss) == MC_OK;
    if (is_server(type)) {
        mc_ui_id_t card = add(p, MC_UI_ROOT, MC_UI_CARD, NULL);
        if (in) {
            char t[32];
            when(p, ss.since, t, sizeof(t));
            mc_text_fmt(p->text, sizeof(p->text), ss.since > 1735689600u ? T(REMOTE_SESSION_SINCE) : T(REMOTE_SESSION),
                        ss.admin ? T(ROLE_ADMIN) : text(ROLE_NAMES[ss.permissions & 3]), t);
            add(p, card, MC_UI_TEXT, p->text);
        } else {
            add(p, card, MC_UI_TEXT,
                type == 3 ? T(REMOTE_OUT_ROOM) : T(REMOTE_OUT_SERVER));
            p->input2 = add(p, card, MC_UI_INPUT, T(REMOTE_PASSWORD));
        }
    }
    mc_ui_id_t list = add(p, MC_UI_ROOT, MC_UI_LIST, NULL);
    if (is_server(type) && !in) {
        icon_item(p, list, T(REMOTE_GUEST), MC_ICON_USER, A_LOGIN_GUEST, 0);
    }
    /* servers answer requests only to those in their access list: after a login */
    if (in) {
        icon_item(p, list, T(REMOTE_REQ_STATUS), MC_ICON_LIST, A_STATUS, 0);
    }
    if (in || !is_server(type)) {
        icon_item(p, list, T(REMOTE_REQ_TELEMETRY), MC_ICON_SLIDERS, A_TELEMETRY, 0);
    }
    if (type == 2) {
        icon_item(p, list, T(REMOTE_REQ_REGIONS), MC_ICON_TOWER, A_REGIONS, 0);
    }
    if (in && type == 2) {
        icon_item(p, list, T(REMOTE_REQ_NEIGHBOURS), MC_ICON_TOWER, A_NEIGHBOURS, 0);
    }
    if (in && ss.admin) {
        icon_item(p, list, T(REMOTE_REQ_ACCESS), MC_ICON_USER, A_ACCESS, 0);
        if (type == 2) {
            icon_item(p, list, T(REMOTE_REGIONS_EDIT), MC_ICON_SLIDERS, A_REGIONS_EDIT, 0);
        }
        icon_item(p, list, T(REMOTE_CONSOLE), MC_ICON_EDIT, A_CONSOLE, 0);
    }
    if (in) {
        icon_item(p, list, T(REMOTE_LOGOUT), MC_ICON_LOCK, A_LOGOUT, 0);
    }
    remote_card(p, type);
    mc_ui_id_t menu = add(p, MC_UI_ROOT, MC_UI_LIST, NULL);
    item(p, menu, T(NAV_BACK), A_BACK, 0);
}

/* Regions of a repeater, changed by console commands (admins). The list is
 * the last regions answer; replies land in the console. */
static void show_regions(page_t *p)
{
    char name[32] = "";
    if (mc_gate_mesh_contact_info(p->app, p->contact_key, &p->info) == MC_OK) {
        snprintf(name, sizeof(name), "%s", p->info.name);
    }
    mc_text_fmt(p->text, sizeof(p->text), T(REGIONS_TITLE), name);
    add(p, MC_UI_ROOT, MC_UI_HEADING, p->text);
    hint(p);
    add(p, MC_UI_ROOT, MC_UI_TEXT, T(REGIONS_HINT));
    p->remote_seen = remote_state(p);
    mc_gate_mesh_remote_t *r = &p->remote;
    bool known = mc_gate_mesh_remote(p->app, r) == MC_OK && r->kind == MC_GATE_MESH_REMOTE_REGIONS &&
                 r->state == MC_GATE_MESH_REMOTE_DONE && memcmp(r->key, p->contact_key, MC_GATE_MESH_KEY_LEN) == 0;
    mc_ui_id_t list = add(p, MC_UI_ROOT, MC_UI_LIST, NULL);
    char region[32];
    int n = 0;
    for (int i = 0; known && region_at(r->text, i, region, sizeof(region)); i++, n++) {
        mc_text_fmt(p->text, sizeof(p->text), T(REGIONS_REMOVE), region);
        icon_item(p, list, p->text, MC_ICON_TRASH, A_REGION_REMOVE, i);
    }
    if (!n) {
        icon_item(p, list, known ? T(REMOTE_REGIONS_ALL) : T(REGIONS_UNKNOWN), MC_ICON_TOWER, A_REGIONS, 0);
    }
    mc_ui_id_t card = add(p, MC_UI_ROOT, MC_UI_CARD, NULL);
    input(p, card, T(REGIONS_ADD));
    mc_ui_id_t menu = add(p, MC_UI_ROOT, MC_UI_LIST, NULL);
    icon_item(p, menu, T(REGIONS_SAVE), MC_ICON_DOWNLOAD, A_REGIONS_SAVE, 0);
    icon_item(p, menu, T(REMOTE_REQ_REGIONS), MC_ICON_TOWER, A_REGIONS, 0);
    icon_item(p, menu, T(REMOTE_CONSOLE), MC_ICON_EDIT, A_CONSOLE, 0);
    item(p, menu, T(NAV_BACK), A_BACK, 0);
}

static void show_console(page_t *p)
{
    char name[32] = "";
    if (mc_gate_mesh_contact_info(p->app, p->contact_key, &p->info) == MC_OK) {
        snprintf(name, sizeof(name), "%s", p->info.name);
    }
    mc_text_fmt(p->text, sizeof(p->text), T(CONSOLE_TITLE), name);
    add(p, MC_UI_ROOT, MC_UI_HEADING, p->text);
    hint(p);
    uint32_t idx[CHAT_PAGE];
    int n = 0;
    for (uint32_t i = 0; n < CHAT_PAGE && mc_gate_mesh_message_ex(p->app, i, &p->msg) == MC_OK; i++) {
        const mc_gate_mesh_message_t *m = &p->msg.m;
        if (is_cli(&p->msg) && m->channel == MC_GATE_MESH_DIRECT &&
            memcmp(m->key, p->contact_key, MC_GATE_MESH_KEY_LEN) == 0) {
            idx[n++] = i;
        }
    }
    if (!n) {
        add(p, MC_UI_ROOT, MC_UI_TEXT, T(CONSOLE_NONE));
    }
    for (int k = n - 1; k >= 0; k--) {
        if (mc_gate_mesh_message_ex(p->app, idx[k], &p->msg) != MC_OK) {
            continue;
        }
        char t[32];
        when(p, p->msg.m.time, t, sizeof(t));
        snprintf(p->text, sizeof(p->text), "%s\n%s", p->msg.m.text, t);
        mc_ui_id_t b = add(p, MC_UI_ROOT, MC_UI_BUBBLE, p->text);
        mc_gate_ui_set_value(p->app, b, p->msg.m.state != MC_GATE_MESH_IN);
    }
    on_tap(p, add(p, MC_UI_ROOT, MC_UI_CHIPS, CLI_CHIPS), A_CLI_PICK, -1);
    input(p, MC_UI_ROOT, T(CONSOLE_INPUT));
    mc_ui_id_t menu = add(p, MC_UI_ROOT, MC_UI_LIST, NULL);
    item(p, menu, T(NAV_BACK), A_BACK, 0);
}

/* ---- positions -------------------------------------------------------------- */

/* cos of degrees, without libm (series, enough for distances on the ground). */
static double cos_deg(double d)
{
    double x = d * 3.14159265358979 / 180.0, x2 = x * x;
    return 1 - x2 / 2 * (1 - x2 / 12 * (1 - x2 / 30 * (1 - x2 / 56 * (1 - x2 / 90 * (1 - x2 / 132)))));
}

static double sqrt_d(double v)
{
    if (v <= 0) {
        return 0;
    }
    double r = v > 1 ? v / 2 : 1;
    for (int i = 0; i < 64; i++) {
        r = 0.5 * (r + v / r);
    }
    return r;
}

/* Metres and compass direction (8 points) from @p a to @p b, flat-earth
 * approximation (fine within radio range). */
static uint32_t distance(int32_t lat_a, int32_t lon_a, int32_t lat_b, int32_t lon_b, const char **dir)
{
    double dlat = (lat_b - lat_a) / 1e6, dlon = (lon_b - lon_a) / 1e6;
    if (dlon > 180) {
        dlon -= 360;
    } else if (dlon < -180) {
        dlon += 360;
    }
    double north = dlat * 111195.0, east = dlon * 111195.0 * cos_deg((lat_a + lat_b) / 2e6);
    double ax = east < 0 ? -east : east, ay = north < 0 ? -north : north;
    int s;
    if (ax <= ay * 0.41421) {
        s = north >= 0 ? 0 : 4;
    } else if (ay <= ax * 0.41421) {
        s = east >= 0 ? 2 : 6;
    } else {
        s = east >= 0 ? (north >= 0 ? 1 : 3) : (north >= 0 ? 7 : 5);
    }
    *dir = text(DIRS[s]);
    double m = sqrt_d(north * north + east * east);
    return m > 4e9 ? 4000000000u : (uint32_t)m;
}

static void distance_text(char *out, size_t size, uint32_t m)
{
    if (m < 1000) {
        snprintf(out, size, "%u m", (unsigned)m);
    } else if (m < 10000) {
        snprintf(out, size, "%u%s%u km", (unsigned)(m / 1000), T(DECIMAL), (unsigned)(m % 1000 / 100));
    } else {
        snprintf(out, size, "%u km", (unsigned)((m + 500) / 1000));
    }
}

static void show_map(page_t *p)
{
    add(p, MC_UI_ROOT, MC_UI_HEADING, T(MAP_TITLE));
    hint(p);
    mc_gate_mesh_prefs_t prefs = {0};
    mc_gate_mesh_info_t info = {0};
    mc_gate_mesh_prefs(p->app, &prefs);
    mc_gate_mesh_info(p->app, &info);
    bool own = prefs.lat_e6 || prefs.lon_e6;
    typedef struct {
        uint8_t key[MC_GATE_MESH_KEY_LEN];
        uint32_t dist;
        const char *dir;
        char name[32];
    } row_t;
    row_t rows[MAX_CONTACTS_SHOWN];
    int n = 0, without = 0, more = 0;
    for (uint32_t i = 0; i < info.contacts; i++) {
        mc_gate_mesh_contact_t c;
        if (mc_gate_mesh_contact(p->app, i, &c) != MC_OK || mc_gate_mesh_contact_info(p->app, c.key, &p->info) != MC_OK) {
            continue;
        }
        if (!p->info.lat_e6 && !p->info.lon_e6) {
            without++;
            continue;
        }
        row_t r = {.dir = ""};
        memcpy(r.key, c.key, MC_GATE_MESH_KEY_LEN);
        snprintf(r.name, sizeof(r.name), "%s", p->info.name);
        r.dist = own ? distance(prefs.lat_e6, prefs.lon_e6, p->info.lat_e6, p->info.lon_e6, &r.dir) : 0;
        /* the nearest (or, without an own position, by name) */
        int at = n;
        while (at > 0 && (own ? rows[at - 1].dist > r.dist : strcmp(rows[at - 1].name, r.name) > 0)) {
            at--;
        }
        if (at >= MAX_CONTACTS_SHOWN) {
            more++;
            continue;
        }
        if (n == MAX_CONTACTS_SHOWN) {
            more++;
            n--;
        }
        memmove(&rows[at + 1], &rows[at], sizeof(rows[0]) * (size_t)(n - at));
        rows[at] = r;
        n++;
    }
    if (own) {
        char la[16], lo[16];
        coord(la, sizeof(la), prefs.lat_e6);
        coord(lo, sizeof(lo), prefs.lon_e6);
        mc_text_fmt(p->text, sizeof(p->text), T(MAP_FROM), la, lo);
        add(p, MC_UI_ROOT, MC_UI_TEXT, p->text);
    } else {
        add(p, MC_UI_ROOT, MC_UI_TEXT,
            T(MAP_NOOWN));
    }
    mc_ui_id_t list = add(p, MC_UI_ROOT, MC_UI_LIST, NULL);
    for (int i = 0; i < n; i++) {
        if (mc_gate_mesh_contact_info(p->app, rows[i].key, &p->info) != MC_OK) {
            continue;
        }
        char la[16], lo[16], d[24], icon[8];
        coord(la, sizeof(la), p->info.lat_e6);
        coord(lo, sizeof(lo), p->info.lon_e6);
        if (own) {
            distance_text(d, sizeof(d), rows[i].dist);
            snprintf(p->text, sizeof(p->text), "%s\n%s %s · %s · %s, %s", p->info.name, d, rows[i].dir,
                     type_name(p->info.type), la, lo);
        } else {
            snprintf(p->text, sizeof(p->text), "%s\n%s · %s, %s", p->info.name, type_name(p->info.type), la, lo);
        }
        memcpy(p->keys[i], rows[i].key, MC_GATE_MESH_KEY_LEN);
        initials(p->info.name, icon);
        icon_item(p, list, p->text, icon, A_CONTACT, i);
    }
    if (!n) {
        add(p, MC_UI_ROOT, MC_UI_TEXT, T(MAP_NONE));
    }
    if (more || without) {
        size_t o = 0;
        p->text[0] = '\0';
        if (more) {
            o = mc_text_fmt(p->text, sizeof(p->text), own ? T(MAP_MORE_FAR) : T(MAP_MORE), NUM(more));
        }
        if (without && o < sizeof(p->text)) {
            char w[64];
            mc_text_fmt(w, sizeof(w), T(MAP_WITHOUT), NUM(without));
            snprintf(p->text + o, sizeof(p->text) - o, "%s%s", o ? " " : "", w);
        }
        add(p, MC_UI_ROOT, MC_UI_TEXT, p->text);
    }
    mc_ui_id_t menu = add(p, MC_UI_ROOT, MC_UI_LIST, NULL);
    item(p, menu, T(NAV_CHATS), A_BACK, 0);
}

static void show(page_t *p, screen_t screen)
{
    draft_save(p);
    if (screen != S_CHANNEL) {
        p->chan_scope_own = false;
    }
    clear(p, screen);
    switch (screen) {
    case S_HOME: show_home(p); break;
    case S_CHAT: show_chat(p); break;
    case S_MESSAGE: show_message(p); break;
    case S_CONTACTS: show_contacts(p); break;
    case S_CONTACT: show_contact(p); break;
    case S_CHANNEL: show_channel(p); break;
    case S_SETTINGS: show_settings(p); break;
    case S_QUICK: show_quick(p); break;
    case S_SEARCH: show_search(p); break;
    case S_ADD: show_add(p); break;
    case S_NEW_CONTACT: show_new_contact(p); break;
    case S_REMOTE: show_remote(p); break;
    case S_CONSOLE: show_console(p); break;
    case S_MAP: show_map(p); break;
    case S_REGIONS: show_regions(p); break;
    }
    p->seen = log_signature(p);
}

/* ---- actions ---------------------------------------------------------------- */

static void open_chat(page_t *p, uint8_t channel, const uint8_t *key, const char *name)
{
    p->chat_channel = channel;
    memset(p->chat_key, 0, sizeof(p->chat_key));
    if (key) {
        memcpy(p->chat_key, key, MC_GATE_MESH_KEY_LEN);
    }
    snprintf(p->chat_name, sizeof(p->chat_name), "%s", name ? name : "");
    p->older = 0;
    show(p, S_CHAT);
}

static void back(page_t *p)
{
    p->share_shown = p->probing = false;
    switch (p->screen) {
    case S_MESSAGE:
    case S_CHANNEL:
        show(p, S_CHAT);
        break;
    case S_CONTACT:
        show(p, p->contact_from);
        break;
    case S_NEW_CONTACT:
        show(p, S_CONTACTS);
        break;
    case S_QUICK:
        show(p, S_SETTINGS);
        break;
    case S_REMOTE:
        p->remote_mine = false;
        show(p, S_CONTACT);
        break;
    case S_CONSOLE:
    case S_REGIONS:
        show(p, S_REMOTE);
        break;
    default:
        show(p, S_HOME);
    }
}

/* Bytes a message may have: in a channel, "<own name>: " goes in front of it. */
static size_t text_room(page_t *p)
{
    size_t room = MC_GATE_MESH_TEXT_MAX;
    mc_gate_mesh_info_t info;
    if (!chat_direct(p) && mc_gate_mesh_info(p->app, &info) == MC_OK) {
        size_t prefix = strnlen(info.name, sizeof(info.name)) + 2;
        room = prefix < room ? room - prefix : 0;
    }
    return room;
}

static void send_text(page_t *p, const char *text)
{
    size_t len = strlen(text), room = text_room(p);
    if (len > room) { /* the radio would cut it: say so and keep the draft */
        mc_text_fmt(p->hint_buf, sizeof(p->hint_buf), T(HINT_TOO_LONG), NUM(len), NUM(room));
        p->hint = p->hint_buf;
        show(p, S_CHAT);
        return;
    }
    char t[MC_GATE_MESH_TEXT_MAX + 1];
    snprintf(t, sizeof(t), "%s", text);
    mc_err_t err = chat_direct(p) ? mc_gate_mesh_send(p->app, p->chat_key, t)
                                  : mc_gate_mesh_send_channel(p->app, p->chat_channel, t);
    if (err == MC_OK) {
        if (p->screen == S_CHAT && p->input) {
            mc_gate_ui_set_text(p->app, p->input, ""); /* the draft is sent */
        }
        p->older = 0;
    } else {
        p->hint = err == MC_ERR_NOT_FOUND ? T(HINT_UNKNOWN_CONTACT) : T(HINT_SEND_FAILED);
    }
    show(p, S_CHAT);
}

/* After a link: the new contact or channel, or the error. */
static void link_added(page_t *p, link_kind_t k, mc_err_t err, uint32_t slot, screen_t stay)
{
    if (err == MC_OK && k == L_CHANNEL) {
        open_chat(p, (uint8_t)slot, NULL, NULL);
        return;
    }
    if (err == MC_OK) {
        p->hint = T(HINT_CONTACT_ADDED);
        p->contact_from = S_CONTACTS;
        show(p, S_CONTACT);
        return;
    }
    p->hint = err == MC_ERR_FULL ? (k == L_CHANNEL ? T(HINT_CHANNELS_FULL) : T(HINT_CONTACTS_FULL))
                                 : T(HINT_LINK_INVALID);
    show(p, stay);
}

/* "#name", "Name" or "Name Schlüssel". */
static void add_channel(page_t *p, char *t)
{
    mc_err_t lerr;
    uint32_t lslot = 0;
    link_kind_t k = import_link(p, t, &lerr, &lslot);
    if (k != L_NONE) {
        link_added(p, k, lerr, lslot, S_ADD);
        return;
    }
    char *psk = strchr(t, ' ');
    if (psk) {
        *psk++ = '\0';
        while (*psk == ' ') {
            psk++;
        }
    }
    uint32_t slot = 0;
    mc_err_t err = mc_gate_mesh_channel_add(p->app, t, psk, &slot);
    if (err == MC_OK) {
        open_chat(p, (uint8_t)slot, NULL, NULL);
        return;
    }
    p->hint = err == MC_ERR_FULL          ? T(HINT_CHANNELS_FULL)
              : err == MC_ERR_INVALID_ARG ? T(HINT_CHANNEL_INVALID)
                                          : T(HINT_CHANNEL_FAILED);
    show(p, S_ADD);
}

/* "region put NAME" or "region remove NAME" to the repeater; the reply comes in the console. */
static void region_command(page_t *p, const char *cmd, const char *name)
{
    char line[64];
    const char *n = name[0] == '#' ? name + 1 : name;
    bool ok = n[0] && strlen(n) < 31;
    for (const char *c = n; ok && *c; c++) {
        ok = (*c >= 'a' && *c <= 'z') || (*c >= 'A' && *c <= 'Z') || (*c >= '0' && *c <= '9') || *c == '-' ||
             *c == '_' || *c == '.';
    }
    if (!ok) {
        p->hint = T(HINT_SCOPE_INVALID);
    } else {
        snprintf(line, sizeof(line), "%s %s", cmd, n);
        mc_err_t err = mc_gate_mesh_command(p->app, p->contact_key, line);
        mc_text_fmt(p->hint_buf, sizeof(p->hint_buf), T(REGIONS_SENT), line);
        p->hint = err == MC_OK ? p->hint_buf : T(HINT_SEND_FAILED);
    }
    show(p, S_REGIONS);
}

static void on_input(page_t *p)
{
    if (p->screen == S_CHAT) {
        if (mc_gate_ui_get_text(p->app, p->input, p->compose, sizeof(p->compose)) == MC_OK && p->compose[0]) {
            send_text(p, p->compose);
        }
        return;
    }
    char t[MC_UI_INPUT_BUF];
    if (mc_gate_ui_get_text(p->app, p->input, t, sizeof(t)) != MC_OK) {
        return;
    }
    switch (p->screen) {
    case S_CONTACTS:
        copy(p->contact_query, sizeof(p->contact_query), t);
        show(p, S_CONTACTS);
        break;
    case S_SEARCH:
        snprintf(p->query, sizeof(p->query), "%s", t);
        show(p, S_SEARCH);
        break;
    case S_ADD:
        if (t[0]) {
            add_channel(p, t);
        }
        break;
    case S_REGIONS:
        if (t[0]) {
            region_command(p, "region put", t);
        }
        break;
    case S_CHANNEL:
        if (t[0]) {
            mc_err_t err = mc_gate_mesh_channel_rename(p->app, p->chat_channel, t);
            p->hint = err == MC_OK ? T(HINT_RENAMED) : T(HINT_NAME_INVALID);
            show(p, S_CHANNEL);
        }
        break;
    case S_SETTINGS:
        if (t[0] && strlen(t) < 32 && mc_gate_mesh_set_name(p->app, t) == MC_OK) {
            mc_gate_mesh_advert(p->app);
            p->hint = T(HINT_NAME_CHANGED);
        } else if (t[0]) {
            p->hint = T(HINT_NAME_INVALID);
        }
        show(p, S_SETTINGS);
        break;
    case S_NEW_CONTACT: {
        mc_err_t err;
        uint32_t slot = 0;
        link_kind_t k = import_link(p, t, &err, &slot);
        if (k != L_NONE) {
            link_added(p, k, err, slot, S_NEW_CONTACT);
        } else {
            copy(p->new_name, sizeof(p->new_name), t); /* the key follows */
        }
        break;
    }
    case S_CONTACT:
        if (t[0]) {
            uint8_t hops[MC_GATE_MESH_PROBE_HOPS];
            int n = parse_path(t, hops);
            mc_err_t err = n < 0 ? MC_ERR_INVALID_ARG : mc_gate_mesh_set_path(p->app, p->contact_key, hops, (uint32_t)n);
            p->hint = err == MC_OK ? T(HINT_PATH_SET) : T(HINT_PATH_INVALID);
            show(p, S_CONTACT);
        }
        break;
    case S_CONSOLE:
        if (t[0]) {
            mc_err_t err = mc_gate_mesh_command(p->app, p->contact_key, t);
            p->hint = err == MC_OK ? NULL : T(HINT_SEND_FAILED);
            show(p, S_CONSOLE);
        }
        break;
    case S_QUICK:
        if (t[0] && p->n_quick < QUICK_MAX) {
            copy(p->quick[p->n_quick++], QUICK_LEN, t);
            quick_save(p);
        }
        show(p, S_QUICK);
        break;
    default:
        break;
    }
}

/* The second input: own position (settings) or the key of a new contact. */
static void on_input2(page_t *p)
{
    char t[MC_UI_INPUT_BUF];
    if (mc_gate_ui_get_text(p->app, p->input2, t, sizeof(t)) != MC_OK || !t[0]) {
        return;
    }
    if (p->screen == S_SETTINGS) {
        mc_gate_mesh_prefs_t prefs;
        const char *c = t;
        int32_t lat = 0, lon = 0;
        while (*c == ' ') {
            c++;
        }
        bool ok = parse_coord(&c, 90000000, &lat) && parse_coord(&c, 180000000, &lon);
        while (ok && *c == ' ') {
            c++;
        }
        if (ok && !*c && mc_gate_mesh_prefs(p->app, &prefs) == MC_OK) {
            prefs.lat_e6 = lat;
            prefs.lon_e6 = lon;
            ok = mc_gate_mesh_set_prefs(p->app, &prefs) == MC_OK;
        } else {
            ok = false;
        }
        p->hint = !ok          ? T(HINT_POS_INVALID)
                  : lat || lon ? T(HINT_POS_SAVED)
                               : T(HINT_POS_REMOVED);
        show(p, S_SETTINGS);
    } else if (p->screen == S_REMOTE) {
        mc_err_t err = strlen(t) > MC_GATE_MESH_PASSWORD_MAX ? MC_ERR_INVALID_ARG
                                                             : mc_gate_mesh_login(p->app, p->contact_key, t);
        p->remote_mine = err == MC_OK;
        p->hint = err == MC_OK              ? NULL
                  : err == MC_ERR_INVALID_ARG ? T(HINT_PASSWORD_LONG)
                                              : T(HINT_SEND_FAILED);
        show(p, S_REMOTE);
    } else if (p->screen == S_NEW_CONTACT) {
        uint8_t pub[32];
        mc_err_t err = MC_ERR_INVALID_ARG;
        if (!p->new_name[0]) {
            p->hint = T(HINT_NAME_FIRST);
        } else if (!parse_hex(t, pub, sizeof(pub))) {
            p->hint = T(HINT_KEY_INVALID);
        } else {
            err = mc_gate_mesh_contact_add(p->app, pub, p->new_name, (uint32_t)p->new_type + 1);
            p->hint = err == MC_ERR_FULL ? T(HINT_CONTACTS_FULL) : T(HINT_KEY_OWN);
        }
        if (err == MC_OK) {
            memcpy(p->contact_key, pub, MC_GATE_MESH_KEY_LEN);
            p->new_name[0] = '\0';
            p->hint = T(HINT_CONTACT_ADDED);
            p->contact_from = S_CONTACTS;
            show(p, S_CONTACT);
            return;
        }
        show(p, S_NEW_CONTACT);
    }
}

/* The third input: the flood scope (settings). */
static void set_scope(page_t *p, const char *name)
{
    mc_gate_mesh_prefs_t prefs;
    if (mc_gate_mesh_prefs(p->app, &prefs) != MC_OK) {
        return;
    }
    snprintf(prefs.scope, sizeof(prefs.scope), "%s", name);
    mc_err_t err = strlen(name) < sizeof(prefs.scope) ? mc_gate_mesh_set_prefs(p->app, &prefs) : MC_ERR_INVALID_ARG;
    if (err != MC_OK) {
        p->hint = T(HINT_SCOPE_INVALID);
    } else if (name[0]) {
        char scope[40];
        snprintf(scope, sizeof(scope), "%s%s", name[0] == '#' ? "" : "#", name);
        mc_text_fmt(p->hint_buf, sizeof(p->hint_buf), T(HINT_SCOPE_SET), scope);
        p->hint = p->hint_buf;
    } else {
        p->hint = T(HINT_SCOPE_CLEARED);
    }
}

static void on_input3(page_t *p)
{
    char t[MC_UI_INPUT_BUF];
    if (mc_gate_ui_get_text(p->app, p->input3, t, sizeof(t)) != MC_OK || !t[0]) {
        return;
    }
    if (p->screen == S_CHANNEL) { /* the channel's own scope */
        mc_gate_mesh_channel_prefs_t prefs = {0};
        mc_gate_mesh_channel_prefs(p->app, p->chat_channel, &prefs);
        const char *name = t[0] == '#' ? t + 1 : t;
        mc_err_t err = MC_ERR_INVALID_ARG;
        size_t len = strlen(name);
        if (len < sizeof(prefs.scope) && strcmp(name, "*") != 0) {
            memcpy(prefs.scope, name, len + 1);
            err = mc_gate_mesh_channel_set_prefs(p->app, p->chat_channel, &prefs);
        }
        p->hint = err == MC_OK ? NULL : T(HINT_SCOPE_INVALID);
        p->chan_scope_own = err != MC_OK;
        show(p, S_CHANNEL);
        return;
    }
    if (p->screen != S_SETTINGS) {
        return;
    }
    set_scope(p, t);
    show(p, S_SETTINGS);
}

/* Starts a login or request here; the page shows its answer. */
static void remote_start(page_t *p, mc_err_t err)
{
    p->remote_mine = err == MC_OK;
    p->hint = err == MC_OK              ? NULL
              : err == MC_ERR_INVALID_STATE ? T(HINT_REGIONS_PATH)
                                            : T(HINT_SEND_FAILED);
    show(p, p->screen == S_REGIONS ? S_REGIONS : S_REMOTE);
}

static void on_click(page_t *p, mc_ui_id_t id, const tap_t *tap, int32_t value)
{
    mc_err_t err;
    switch ((action_t)tap->action) {
    case A_NONE:
        break;
    case A_BACK:
        back(p);
        break;
    case A_CHAT:
        if (tap->arg < p->n_chats) {
            const chat_t *c = &p->chats[tap->arg];
            open_chat(p, c->channel, c->key, c->name);
        }
        break;
    case A_CONTACTS:
        show(p, S_CONTACTS);
        break;
    case A_ADD:
        show(p, S_ADD);
        break;
    case A_SEARCH:
        show(p, S_SEARCH);
        break;
    case A_SETTINGS:
        show(p, S_SETTINGS);
        break;
    case A_UNREAD_ONLY:
        p->unread_only = value != 0;
        show(p, S_HOME);
        break;
    case A_MESSAGE:
        p->msg_seq = (uint32_t)tap->arg;
        if (p->screen == S_SEARCH && find_message(p, p->msg_seq)) {
            const mc_gate_mesh_message_t *m = &p->msg.m;
            p->chat_channel = m->channel;
            memcpy(p->chat_key, m->key, MC_GATE_MESH_KEY_LEN);
            if (m->channel == MC_GATE_MESH_DIRECT) {
                snprintf(p->chat_name, sizeof(p->chat_name), "%s", m->peer);
            } else if (m->channel == MC_GATE_MESH_GONE) {
                snprintf(p->chat_name, sizeof(p->chat_name), "%s", T(CHAT_REMOVED));
            }
            p->older = 0;
        }
        show(p, S_MESSAGE);
        break;
    case A_OLDER:
        p->older += tap->arg;
        p->older = p->older < 0 ? 0 : p->older;
        show(p, S_CHAT);
        break;
    case A_QUICK:
        p->quick_pick = true;
        show(p, S_QUICK);
        break;
    case A_EDIT_QUICK:
        p->quick_pick = false;
        show(p, S_QUICK);
        break;
    case A_QUICK_PICK: {
        int32_t i = tap->arg >= 0 ? tap->arg : value; /* chips tell which one in the value */
        if (i < 0 || i >= p->n_quick) {
            break;
        }
        if (p->screen == S_CHAT) {
            send_text(p, p->quick[i]);
        } else if (confirmed(p, id, T(CONFIRM_REMOVE))) {
            memmove(p->quick[i], p->quick[i + 1], (size_t)(p->n_quick - i - 1) * QUICK_LEN);
            p->n_quick--;
            quick_save(p);
            show(p, S_QUICK);
        }
        break;
    }
    case A_CHAT_INFO:
        if (chat_direct(p)) {
            memcpy(p->contact_key, p->chat_key, MC_GATE_MESH_KEY_LEN);
            p->contact_from = S_CHAT;
            p->share_shown = p->probing = false;
            show(p, S_CONTACT);
        } else {
            show(p, S_CHANNEL);
        }
        break;
    case A_REPLY:
        if (find_message(p, p->msg_seq) && p->msg.m.channel != MC_GATE_MESH_DIRECT) {
            snprintf(p->reply, sizeof(p->reply), "@[%s] ", p->msg.m.peer);
        }
        show(p, S_CHAT);
        break;
    case A_RESEND:
        err = mc_gate_mesh_resend(p->app, p->msg_seq);
        p->hint = err == MC_OK ? T(HINT_RESENT) : T(HINT_SEND_FAILED);
        show(p, S_MESSAGE);
        break;
    case A_BLOCK:
        if (find_message(p, p->msg_seq) && confirmed(p, id, T(CONFIRM_BLOCK))) {
            err = mc_gate_mesh_block(p->app, p->msg.m.peer, true);
            p->hint = err == MC_OK     ? T(HINT_BLOCKED)
                      : err == MC_ERR_FULL ? T(HINT_BLOCK_FULL)
                                           : T(HINT_BLOCK_FAILED);
            show(p, S_CHAT);
        }
        break;
    case A_DELETE:
        if (confirmed(p, id, T(CONFIRM_DELETE))) {
            mc_gate_mesh_message_delete(p->app, p->msg_seq);
            show(p, p->screen == S_MESSAGE ? S_CHAT : p->screen);
        }
        break;
    case A_CONTACT:
        if (tap->arg < MAX_CONTACTS_SHOWN) {
            memcpy(p->contact_key, p->keys[tap->arg], MC_GATE_MESH_KEY_LEN);
            p->contact_from = p->screen == S_MAP ? S_MAP : S_CONTACTS;
            p->share_shown = p->probing = false;
            show(p, S_CONTACT);
        }
        break;
    case A_FILTER:
        p->filter = (uint8_t)((p->filter + 1) % F_COUNT_);
        show(p, S_CONTACTS);
        break;
    case A_SORT:
        p->sort_by_name = !p->sort_by_name;
        show(p, S_CONTACTS);
        break;
    case A_WRITE:
        if (mc_gate_mesh_contact_info(p->app, p->contact_key, &p->info) == MC_OK) {
            open_chat(p, MC_GATE_MESH_DIRECT, p->contact_key, p->info.name);
        }
        break;
    case A_FAVOURITE:
    case A_MUTE:
        if (mc_gate_mesh_contact_info(p->app, p->contact_key, &p->info) == MC_OK) {
            uint8_t bit = tap->action == A_FAVOURITE ? MC_GATE_MESH_CF_FAVOURITE : MC_GATE_MESH_CF_MUTED;
            uint8_t flags = p->info.flags & (MC_GATE_MESH_CF_FAVOURITE | MC_GATE_MESH_CF_MUTED);
            flags = value ? (uint8_t)(flags | bit) : (uint8_t)(flags & ~bit);
            mc_gate_mesh_contact_set_flags(p->app, p->contact_key, flags);
        }
        break;
    case A_RESET_PATH:
        err = mc_gate_mesh_reset_path(p->app, p->contact_key);
        p->hint = err == MC_OK ? T(HINT_PATH_RESET) : T(HINT_FAILED);
        show(p, S_CONTACT);
        break;
    case A_SHARE:
        p->share_shown = true;
        show(p, p->screen);
        break;
    case A_FORGET:
        if (confirmed(p, id, T(CONFIRM_FORGET))) {
            err = mc_gate_mesh_contact_remove(p->app, p->contact_key);
            p->hint = err == MC_OK ? T(HINT_FORGOTTEN) : T(HINT_FORGET_FAILED);
            show(p, S_CONTACTS);
        }
        break;
    case A_NOTIFY:
    case A_KEEP: { /* a choice: the value is the chosen option */
        mc_gate_mesh_channel_prefs_t prefs = {0};
        mc_gate_mesh_channel_prefs(p->app, p->chat_channel, &prefs);
        if (tap->action == A_NOTIFY && value >= 0 && value <= MC_GATE_MESH_NOTIFY_NONE) {
            prefs.notify = (uint8_t)value;
        } else if (tap->action == A_KEEP && value >= 0 && (size_t)value < sizeof(KEEP_DAYS) / sizeof(KEEP_DAYS[0])) {
            prefs.keep_days = KEEP_DAYS[value];
        }
        mc_gate_mesh_channel_set_prefs(p->app, p->chat_channel, &prefs);
        break; /* the choice already shows it */
    }
    case A_CHAN_SCOPE: { /* like the node, none, own (the name is typed next) */
        mc_gate_mesh_channel_prefs_t prefs = {0};
        mc_gate_mesh_channel_prefs(p->app, p->chat_channel, &prefs);
        p->chan_scope_own = value == 2;
        if (value == 0 || value == 1) {
            snprintf(prefs.scope, sizeof(prefs.scope), "%s", value == 1 ? "*" : "");
            mc_gate_mesh_channel_set_prefs(p->app, p->chat_channel, &prefs);
        }
        show(p, S_CHANNEL);
        break;
    }
    case A_UNBLOCK: {
        char name[32];
        if (mc_gate_mesh_blocked(p->app, (uint32_t)tap->arg, name) == MC_OK) {
            mc_gate_mesh_block(p->app, name, false);
        }
        show(p, S_CHANNEL);
        break;
    }
    case A_CLEAR:
        if (confirmed(p, id, T(CONFIRM_CLEAR))) {
            mc_gate_mesh_chat_clear(p->app, p->chat_channel, p->chat_key);
            p->hint = T(HINT_CLEARED);
            show(p, p->chat_channel == MC_GATE_MESH_GONE ? S_HOME : S_CHAT);
        }
        break;
    case A_REMOVE_CHANNEL:
        if (confirmed(p, id, T(CONFIRM_REMOVE_CHANNEL))) {
            err = mc_gate_mesh_channel_remove(p->app, p->chat_channel);
            p->hint = err == MC_OK ? T(HINT_CHANNEL_REMOVED) : T(HINT_REMOVE_FAILED);
            show(p, S_HOME);
        }
        break;
    case A_ADVERT:
    case A_ADVERT_LOCAL:
        err = tap->action == A_ADVERT ? mc_gate_mesh_advert(p->app) : mc_gate_mesh_advert_local(p->app);
        mc_gate_ui_set_text(p->app, id, err == MC_OK ? T(ADVERT_DONE) : T(ADVERT_FAILED));
        break;
    case A_NEW_CONTACTS:
    case A_SHARE_POS:
    case A_AUTO_ADVERT: { /* change one setting, keep the others */
        mc_gate_mesh_prefs_t prefs;
        if (mc_gate_mesh_prefs(p->app, &prefs) != MC_OK) {
            break;
        }
        if (tap->action == A_NEW_CONTACTS) {
            prefs.notify_new_contacts = value != 0;
        } else if (tap->action == A_SHARE_POS) {
            prefs.share_position = value != 0;
        } else if (value >= 0 && (size_t)value < sizeof(ADVERT_HOURS) / sizeof(ADVERT_HOURS[0])) {
            prefs.advert_hours = ADVERT_HOURS[value];
        }
        mc_gate_mesh_set_prefs(p->app, &prefs);
        break; /* the switch or choice already shows it */
    }
    case A_NEW_CONTACT:
        p->new_name[0] = '\0';
        show(p, S_NEW_CONTACT);
        break;
    case A_NEW_TYPE:
        p->new_type = value >= 0 && value <= 3 ? (uint8_t)value : 0;
        break;
    case A_CLIPBOARD:
        import_clipboard(p);
        show(p, p->screen);
        break;
    case A_COPY:
        if (share_link(p, p->link, sizeof(p->link))) {
            err = mc_gate_fs_write(p->app, CLIPBOARD, p->link, strlen(p->link));
            mc_gate_ui_set_text(p->app, id, err == MC_OK ? T(COPY_DONE) : T(COPY_FAILED));
        }
        break;
    case A_PING:
    case A_TRACE:
        err = tap->action == A_PING ? mc_gate_mesh_ping(p->app, p->contact_key)
                                    : mc_gate_mesh_trace(p->app, p->contact_key);
        p->probing = err == MC_OK;
        p->hint = err == MC_OK              ? NULL
                  : err == MC_ERR_INVALID_STATE ? T(HINT_TRACE_PATH)
                                                : T(HINT_SEND_FAILED);
        show(p, S_CONTACT);
        break;
    case A_REMOTE:
        p->remote_mine = false;
        show(p, S_REMOTE);
        break;
    case A_LOGIN_GUEST:
        remote_start(p, mc_gate_mesh_login(p->app, p->contact_key, ""));
        break;
    case A_LOGOUT:
        mc_gate_mesh_logout(p->app, p->contact_key);
        p->remote_mine = false;
        p->hint = T(HINT_LOGGED_OUT);
        show(p, S_REMOTE);
        break;
    case A_STATUS:
    case A_TELEMETRY:
    case A_REGIONS: {
        uint32_t kind = tap->action == A_STATUS      ? MC_GATE_MESH_REMOTE_STATUS
                        : tap->action == A_TELEMETRY ? MC_GATE_MESH_REMOTE_TELEMETRY
                                                     : MC_GATE_MESH_REMOTE_REGIONS;
        remote_start(p, mc_gate_mesh_request(p->app, p->contact_key, kind));
        break;
    }
    case A_CONSOLE:
        show(p, S_CONSOLE);
        break;
    case A_ACCESS:
    case A_NEIGHBOURS:
        remote_start(p, mc_gate_mesh_request(p->app, p->contact_key,
                                             tap->action == A_ACCESS ? MC_GATE_MESH_REMOTE_ACCESS
                                                                     : MC_GATE_MESH_REMOTE_NEIGHBOURS));
        break;
    case A_REGIONS_EDIT:
        show(p, S_REGIONS);
        break;
    case A_REGION_REMOVE: {
        char name[32];
        if (mc_gate_mesh_remote(p->app, &p->remote) == MC_OK &&
            region_at(p->remote.text, tap->arg, name, sizeof(name))) {
            region_command(p, "region remove", name);
        }
        break;
    }
    case A_REGIONS_SAVE:
        err = mc_gate_mesh_command(p->app, p->contact_key, "region save");
        mc_text_fmt(p->hint_buf, sizeof(p->hint_buf), T(REGIONS_SENT), "region save");
        p->hint = err == MC_OK ? p->hint_buf : T(HINT_SEND_FAILED);
        show(p, S_REGIONS);
        break;
    case A_REGION_PICK: {
        char name[32];
        if (mc_gate_mesh_remote(p->app, &p->remote) == MC_OK && region_at(p->remote.text, value, name, sizeof(name))) {
            set_scope(p, name);
            show(p, S_REMOTE);
        }
        break;
    }
    case A_CLI_PICK: {
        char cmd[24]; /* chip @p value of CLI_CHIPS */
        int i = 0;
        const char *c = CLI_CHIPS;
        while (i < value && (c = strchr(c, '|')) != NULL) {
            c++;
            i++;
        }
        if (!c || value < 0) {
            break;
        }
        const char *e = strchr(c, '|');
        snprintf(cmd, sizeof(cmd), "%.*s", (int)(e ? (size_t)(e - c) : strlen(c)), c);
        err = mc_gate_mesh_command(p->app, p->contact_key, cmd);
        p->hint = err == MC_OK ? NULL : T(HINT_SEND_FAILED);
        show(p, S_CONSOLE);
        break;
    }
    case A_MAP:
        show(p, S_MAP);
        break;
    case A_SCOPE_CLEAR:
        set_scope(p, "");
        show(p, S_SETTINGS);
        break;
    case A_EXPORT:
        if (confirmed(p, id, T(EXPORT_CONFIRM))) {
            err = mc_gate_mesh_export(p->app);
            if (err == MC_OK) {
                mc_text_fmt(p->text, sizeof(p->text), T(EXPORT_DONE), MC_GATE_MESH_EXPORT_FILE);
                mc_gate_ui_set_text(p->app, id, p->text);
            } else {
                mc_gate_ui_set_text(p->app, id, err == MC_ERR_NOT_SUPPORTED ? T(EXPORT_NOCARD) : T(EXPORT_FAILED));
            }
        }
        break;
    case A_IMPORT:
        if (confirmed(p, id, T(IMPORT_CONFIRM))) {
            mc_gate_mesh_import_t im = {0};
            err = mc_gate_mesh_import(p->app, &im);
            if (err == MC_OK) {
                mc_text_fmt(p->hint_buf, sizeof(p->hint_buf), im.identity ? T(IMPORT_DONE_IDENTITY) : T(IMPORT_DONE),
                            NUM(im.contacts), NUM(im.channels), im.skipped ? T(IMPORT_SKIPPED) : "");
                p->hint = p->hint_buf;
            } else {
                if (err == MC_ERR_INVALID_ARG) {
                    p->hint = T(IMPORT_INVALID);
                } else if (err == MC_ERR_NOT_SUPPORTED) {
                    p->hint = T(IMPORT_UNSUPPORTED);
                } else {
                    mc_text_fmt(p->hint_buf, sizeof(p->hint_buf), T(IMPORT_NOFILE_EXPORT), MC_GATE_MESH_EXPORT_FILE);
                    p->hint = p->hint_buf;
                }
            }
            show(p, S_SETTINGS);
        }
        break;
    }
}

mc_err_t app_meshcore_main(mc_app_t *app)
{
    s_app = app;
    page_t *p = mc_gate_mem_alloc(app, MC_GATE_MEM_PSRAM, sizeof(*p));
    if (!p) {
        return MC_ERR_NO_MEM;
    }
    memset(p, 0, sizeof(*p));
    p->app = app;
    mc_ui_id_t probe = 0;
    mc_err_t err = mc_gate_ui_add(app, MC_UI_ROOT, MC_UI_TEXT, "", &probe);
    if (err != MC_OK) {
        mc_gate_mem_free(app, p);
        return err == MC_ERR_NOT_SUPPORTED ? MC_OK : err;
    }
    mc_gate_ui_remove(app, probe);
    quick_load(p);
    show(p, S_HOME);

    for (;;) {
        mc_ui_event_t ev;
        err = mc_gate_ui_next_event(app, &ev, POLL_MS);
        if (err == MC_ERR_TIMEOUT) {
            /* new, read or delivered messages, new contacts: show them (not while typing a search) */
            if (p->screen != S_ADD && p->screen != S_SEARCH && p->screen != S_NEW_CONTACT &&
                ((p->screen != S_REGIONS && log_signature(p) != p->seen) || /* typing a region there */
                 (p->screen == S_CONTACT && probe_state(p) != p->probe_seen) ||
                 ((p->screen == S_REMOTE || p->screen == S_REGIONS) && remote_state(p) != p->remote_seen))) {
                show(p, p->screen);
            }
            continue;
        }
        if (err != MC_OK || ev.kind == MC_UI_EV_QUIT) {
            break;
        }
        if (ev.kind == MC_UI_EV_FOREGROUND) {
            show(p, p->screen);
        } else if (ev.kind == MC_UI_EV_CHANGE && ev.id == p->input && p->input) {
            on_input(p);
        } else if (ev.kind == MC_UI_EV_CHANGE && ev.id == p->input2 && p->input2) {
            on_input2(p);
        } else if (ev.kind == MC_UI_EV_CHANGE && ev.id == p->input3 && p->input3) {
            on_input3(p);
        } else if (ev.kind == MC_UI_EV_CLICK || ev.kind == MC_UI_EV_CHANGE) {
            for (int i = 0; i < p->n_taps; i++) {
                if (p->taps[i].id == ev.id) {
                    tap_t t = p->taps[i]; /* the page may be rebuilt */
                    if (p->confirm && p->confirm != ev.id) {
                        p->confirm = 0;
                    }
                    on_click(p, ev.id, &t, ev.value);
                    break;
                }
            }
        }
    }
    draft_save(p);
    mc_gate_mem_free(app, p);
    return err == MC_OK ? MC_OK : err;
}
