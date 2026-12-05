# MeshCore app for Mosscode

**English** · [Deutsch](README.de.md)

> [!WARNING]
> **Never tested on real hardware.** Mosscode has so far only run in the desktop simulator and in host tests. The drivers for the M5Stack PaperMono (e-paper, touch, LoRa, NFC, power) have not run on a real device yet; hardware bring-up starts in mid-December 2026. Flashing may fail or leave the device in a state that needs recovery. Use at your own risk.

Chat over LoRa with all MeshCore devices in range, modeled on the MeshCore companion app: chats, contacts, channels, repeaters, rooms and sensors (login, status, telemetry, regions, console), positions, export and import. The OS itself runs the node (service `mc_mesh`); it also receives while the app is closed.

*MeshCore is an independent project ([github.com/meshcore-dev/MeshCore](https://github.com/meshcore-dev/MeshCore)). This app is not officially part of it.*

## Screenshots

*Screenshots from the simulator, German UI.*

**Chats and contacts**

<table>
<tr>
<td align="center"><img src="docs/images/19-meshcore-chats.png" width="200" alt="Chats"><br>Chats</td>
<td align="center"><img src="docs/images/28-meshcore-chat.png" width="200" alt="Chat"><br>Chat</td>
<td align="center"><img src="docs/images/20-meshcore-kontakte.png" width="200" alt="Contacts"><br>Contacts</td>
<td align="center"><img src="docs/images/24-meshcore-kontakt.png" width="200" alt="Contact"><br>Contact</td>
</tr>
</table>

**Channels**

<table>
<tr>
<td align="center"><img src="docs/images/27-meshcore-kontakt-qr.png" width="200" alt="Contact as QR code"><br>Contact as QR code</td>
<td align="center"><img src="docs/images/32-meshcore-kanal.png" width="200" alt="Channel"><br>Channel</td>
<td align="center"><img src="docs/images/33-meshcore-kanal-qr.png" width="200" alt="Channel as QR code"><br>Channel as QR code</td>
<td align="center"><img src="docs/images/86-meshcore-kanal-bereich.png" width="200" alt="Channel region"><br>Channel region</td>
</tr>
</table>

**Repeaters and tools**

<table>
<tr>
<td align="center"><img src="docs/images/22-meshcore-repeater-trace.png" width="200" alt="Repeater trace"><br>Repeater trace</td>
<td align="center"><img src="docs/images/23-meshcore-repeater-verwaltung.png" width="200" alt="Repeater management"><br>Repeater management</td>
<td align="center"><img src="docs/images/26-meshcore-telemetrie.png" width="200" alt="Telemetry"><br>Telemetry</td>
<td align="center"><img src="docs/images/31-meshcore-positionen.png" width="200" alt="Positions"><br>Positions</td>
</tr>
</table>

**Area**

<table>
<tr>
<td align="center"><img src="docs/images/18-meshcore-bereich.png" width="200" alt="Area"><br>Area</td>
</tr>
</table>

| | |
| --- | --- |
| ID | `os.mosscode.meshcore` |
| Version | 0.6.1 (in the manifest in `app_meshcore.c`; tags `vX.Y.Z`) |
| Type | built-in C app (layer L6), preinstalled, removable in the store |
| Permissions | `LORA_RX`, `LORA_TX`, `SD` (links in `clipboard.txt`, export/import) |

## Integration

The app is an ESP-IDF component (`CMakeLists.txt` also builds it for the host) and talks to the OS only through the gate (`mc_gate.h`). It uses the mesh functions from gate ABI 0.9 to 0.11, which exist only for C apps so far, not for WebAssembly.

The OS repo [mosscode-os/mosscode](https://github.com/mosscode-os/mosscode) includes this repo as a Git submodule at `apps/app_meshcore`. It is built and tested there (host build, simulator demo, firmware, layer check):

```sh
cd mosscode
git submodule update --init apps/app_meshcore
tools/ci.sh
```

A new version of the app reaches the OS by pointing the submodule there at the new commit.

## License

MIT, see [LICENSE](LICENSE).
