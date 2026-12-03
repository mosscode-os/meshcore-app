# STATUS – MeshCore-App (`os.mosscode.meshcore`)

## Aktueller Stand
- Version 0.8.1 (für Mosscode 0.37.0, Gate-ABI 0.22): Zahlen mit den Mehrzahlformen der Sprache (`mc_gate_text_n`), z. B. polnisch 2 przeskoki, 5 przeskoków.
- Version 0.8.0 (für Mosscode 0.36.0, Gate-ABI 0.21): Nachrichten im mehrzeiligen Feld (bis 160 Bytes, im Kanal abzüglich „Name: “; zu lange werden nicht abgeschnitten, sondern mit Hinweis zurückgehalten). Bereich (Region) je Kanal in den Kanal-Einstellungen (wie eingestellt, ohne, eigener). Verwaltung von Repeatern: Nachbarn und Zugriffsliste abfragen, Regionen verwalten (Befehle `region put/remove/save`, Antworten in der Konsole). Nachbarn und Zugriffsliste nur gegen den Test-Server im Host-Test geprüft.
- Version 0.7.0 (für mosscode v0.27.0, Gate-ABI 0.14): Deutsch und Englisch. Alle Texte in `strings.tsv` (346, Tabelle `meshcore_texts`, erzeugt mit `tools/lang/gen_strings.py` des OS); englische Begriffe wie in den MeshCore-Apps (Advert, Repeater, Room, Flood, Path, Trace, Ping, Telemetry, Scope). Zahlen mit Dezimalzeichen der Sprache; ein Weg von Hand nimmt „direkt“ und „direct“. Sprachpakete können die Texte im Abschnitt `[os.mosscode.meshcore]` übersetzen.
- Version 0.6.1 (im OS ab v0.24.3): Chats, Chat, Nachrichten-Details, Kontakte, Kontakt-Details, Kontakt hinzufügen (Schlüssel, Links aus `clipboard.txt`), Kanal-Einstellungen, Suche, Einstellungen (Name, Position, automatisch bekannt machen, Bereich, Export/Import), Verwaltung von Repeatern, Räumen und Sensoren (Anmelden, Status, Telemetrie, Regionen, Konsole), Positionen. Details zum Mesh-Dienst stehen in `mosscode/STATUS.md`.
- Bis 30.11.2026 Teil des OS-Repos (`apps/app_meshcore`), mit Historie hierher umgezogen; das OS bindet dieses Repo als Submodul an derselben Stelle ein.

## Offene Aufgaben
- MeshCore, noch fehlend gegenüber der Android-App: QR-Codes scannen (keine Kamera: Links kommen über `clipboard.txt`), Karte als Grafik (bisher Liste mit Entfernung und Richtung), Anmelden, Status, Regionen, Konsole und Raum-Beiträge nur gegen den Test-Server im Host-Test geprüft, nicht gegen echte Repeater-/Raum-Firmware. Trace nur über 1-Byte-Weg-Hashes; ein Trace-Ergebnis mit echten Repeatern ist ungetestet (der Host-Test hat keinen weiterleitenden Knoten). Dazu: Weiterlaufen im Ruhezustand (nach Strommessung).
- Mit echten Repeatern und Räumen prüfen (Hardware ab 16.12.2026), auch Nachbarn, Zugriffsliste, Regionen und Bereich je Kanal.

## Entscheidungen
- Bleibt eine eingebaute C-App (ab Werk installiert, entfernbar), weil die Mesh-Funktionen ab Gate-ABI 0.9 nur für C-Apps da sind. Eigenes Repo, damit App-Änderungen nicht im OS-Repo liegen; eingebunden als Submodul.

## Bekannte Probleme
- Keine bekannt. Die leere Chatliste nach „← Chats“ von der weit gescrollten Einstellungsseite lag am OS (eine geleerte Seite behielt ihre Scrollposition) und ist dort ab v0.24.3 behoben.
