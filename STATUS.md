# STATUS – MeshCore-App (`os.mosscode.meshcore`)

## Aktueller Stand
- Version 0.7.0 (für mosscode v0.27.0, Gate-ABI 0.14): Deutsch und Englisch. Alle Texte in `strings.tsv` (346, Tabelle `meshcore_texts`, erzeugt mit `tools/lang/gen_strings.py` des OS); englische Begriffe wie in den MeshCore-Apps (Advert, Repeater, Room, Flood, Path, Trace, Ping, Telemetry, Scope). Zahlen mit Dezimalzeichen der Sprache; ein Weg von Hand nimmt „direkt“ und „direct“. Sprachpakete können die Texte im Abschnitt `[os.mosscode.meshcore]` übersetzen.
- Version 0.6.1 (im OS ab v0.24.3): Chats, Chat, Nachrichten-Details, Kontakte, Kontakt-Details, Kontakt hinzufügen (Schlüssel, Links aus `clipboard.txt`), Kanal-Einstellungen, Suche, Einstellungen (Name, Position, automatisch bekannt machen, Bereich, Export/Import), Verwaltung von Repeatern, Räumen und Sensoren (Anmelden, Status, Telemetrie, Regionen, Konsole), Positionen. Details zum Mesh-Dienst stehen in `mosscode/STATUS.md`.
- Bis 30.11.2026 Teil des OS-Repos (`apps/app_meshcore`), mit Historie hierher umgezogen; das OS bindet dieses Repo als Submodul an derselben Stelle ein.

## Offene Aufgaben
- MeshCore, noch fehlend gegenüber der Android-App: QR-Codes scannen (keine Kamera: Links kommen über `clipboard.txt`), Karte als Grafik (bisher Liste mit Entfernung und Richtung), Bereich je Kanal und Regionen-Verwaltung über eigene Menüs (geht über die Konsole), Zugriffsliste und Nachbarn eines Repeaters als eigene Abfrage (geht über die Konsole). Anmelden, Status, Regionen, Konsole und Raum-Beiträge nur gegen den Test-Server im Host-Test geprüft, nicht gegen echte Repeater-/Raum-Firmware. Trace nur über 1-Byte-Weg-Hashes; ein Trace-Ergebnis mit echten Repeatern ist ungetestet (der Host-Test hat keinen weiterleitenden Knoten). Dazu: Weiterlaufen im Ruhezustand (nach Strommessung), WASM-Importe für Gate 0.9–0.11, Hashtag-Kanäle, Position und Bereich mit `-` in der Demo (Ziffern und Zeichen liegen auf der Symbolebene der OS-Tastatur, die Demo tippt nur Buchstaben).
- Mit echten Repeatern und Räumen prüfen (Hardware ab 16.12.2026).

## Entscheidungen
- Bleibt eine eingebaute C-App (ab Werk installiert, entfernbar), weil die Mesh-Funktionen ab Gate-ABI 0.9 nur für C-Apps da sind. Eigenes Repo, damit App-Änderungen nicht im OS-Repo liegen; eingebunden als Submodul.

## Bekannte Probleme
- Keine bekannt. Die leere Chatliste nach „← Chats“ von der weit gescrollten Einstellungsseite lag am OS (eine geleerte Seite behielt ihre Scrollposition) und ist dort ab v0.24.3 behoben.
