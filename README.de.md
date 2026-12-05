# MeshCore-App für Mosscode

[English](README.md) · **Deutsch**

> [!WARNING]
> **Noch nie auf echter Hardware getestet.** Mosscode lief bisher nur im Simulator auf dem PC und in Host-Tests. Die Treiber für das M5Stack PaperMono (E-Paper, Touch, LoRa, NFC, Energie) liefen noch auf keinem echten Gerät; die Inbetriebnahme beginnt Mitte Dezember 2026. Flashen kann fehlschlagen oder das Gerät in einen Zustand bringen, der eine Wiederherstellung braucht. Nutzung auf eigene Gefahr.

Chat über LoRa mit allen MeshCore-Geräten in Reichweite, nach dem Vorbild der MeshCore-Companion-App: Chats, Kontakte, Kanäle, Repeater, Räume und Sensoren (Anmelden, Status, Telemetrie, Regionen, Konsole), Positionen, Export und Import. Den Knoten selbst betreibt das OS (Dienst `mc_mesh`); er empfängt auch, während die App geschlossen ist.

*MeshCore ist ein unabhängiges Projekt ([github.com/meshcore-dev/MeshCore](https://github.com/meshcore-dev/MeshCore)). Diese App gehört nicht offiziell dazu.*

## Bilder

*Bilder aus dem Simulator, deutsche Oberfläche.*

**Chats und Kontakte**

<table>
<tr>
<td align="center"><img src="docs/images/19-meshcore-chats.png" width="200" alt="Chats"><br>Chats</td>
<td align="center"><img src="docs/images/28-meshcore-chat.png" width="200" alt="Chat"><br>Chat</td>
<td align="center"><img src="docs/images/20-meshcore-kontakte.png" width="200" alt="Kontakte"><br>Kontakte</td>
<td align="center"><img src="docs/images/24-meshcore-kontakt.png" width="200" alt="Kontakt"><br>Kontakt</td>
</tr>
</table>

**Kanäle**

<table>
<tr>
<td align="center"><img src="docs/images/27-meshcore-kontakt-qr.png" width="200" alt="Kontakt als QR-Code"><br>Kontakt als QR-Code</td>
<td align="center"><img src="docs/images/32-meshcore-kanal.png" width="200" alt="Kanal"><br>Kanal</td>
<td align="center"><img src="docs/images/33-meshcore-kanal-qr.png" width="200" alt="Kanal als QR-Code"><br>Kanal als QR-Code</td>
<td align="center"><img src="docs/images/86-meshcore-kanal-bereich.png" width="200" alt="Kanalbereich"><br>Kanalbereich</td>
</tr>
</table>

**Repeater und Werkzeuge**

<table>
<tr>
<td align="center"><img src="docs/images/22-meshcore-repeater-trace.png" width="200" alt="Repeater-Trace"><br>Repeater-Trace</td>
<td align="center"><img src="docs/images/23-meshcore-repeater-verwaltung.png" width="200" alt="Repeater-Verwaltung"><br>Repeater-Verwaltung</td>
<td align="center"><img src="docs/images/26-meshcore-telemetrie.png" width="200" alt="Telemetrie"><br>Telemetrie</td>
<td align="center"><img src="docs/images/31-meshcore-positionen.png" width="200" alt="Positionen"><br>Positionen</td>
</tr>
</table>

**Bereich**

<table>
<tr>
<td align="center"><img src="docs/images/18-meshcore-bereich.png" width="200" alt="Bereich"><br>Bereich</td>
</tr>
</table>

| | |
| --- | --- |
| ID | `os.mosscode.meshcore` |
| Version | 0.6.1 (im Manifest in `app_meshcore.c`; Tags `vX.Y.Z`) |
| Art | eingebaute C-App (Schicht L6), ab Werk installiert, im Store entfernbar |
| Rechte | `LORA_RX`, `LORA_TX`, `SD` (Links in `clipboard.txt`, Export/Import) |

## Einbindung

Die App ist eine ESP-IDF-Komponente (`CMakeLists.txt` baut sie auch für den Host) und spricht nur über das Gate (`mc_gate.h`) mit dem OS. Sie nutzt die Mesh-Funktionen aus Gate-ABI 0.9 bis 0.11, die es bisher nur für C-Apps gibt, nicht für WebAssembly.

Das OS-Repo [mosscode-os/mosscode](https://github.com/mosscode-os/mosscode) bindet dieses Repo als Git-Submodul unter `apps/app_meshcore` ein. Gebaut und getestet wird sie dort (Host-Build, Simulator-Demo, Firmware, Schichtprüfung):

```sh
cd mosscode
git submodule update --init apps/app_meshcore
tools/ci.sh
```

Eine neue Version der App kommt ins OS, indem dort das Submodul auf den neuen Commit gesetzt wird.

## Lizenz

MIT, siehe [LICENSE](LICENSE).
