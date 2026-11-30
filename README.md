# MeshCore-App für Mosscode

Chat über LoRa mit allen MeshCore-Geräten in Reichweite, nach dem Vorbild der MeshCore-Companion-App: Chats, Kontakte, Kanäle, Repeater, Räume und Sensoren (Anmelden, Status, Telemetrie, Regionen, Konsole), Positionen, Export und Import. Den Knoten selbst betreibt das OS (Dienst `mc_mesh`); er empfängt auch, während die App geschlossen ist.

| | |
| --- | --- |
| ID | `os.mosscode.meshcore` |
| Version | 0.6.0 (im Manifest in `app_meshcore.c`; Tags `vX.Y.Z`) |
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
