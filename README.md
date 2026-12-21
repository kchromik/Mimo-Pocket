# Mimo Pocket

Ein runder Sprachrekorder zum Selberbauen. Ein Tipp startet die Aufnahme, die WAV-Datei bleibt auf deiner microSD. Über WLAN holst du Memos auf den Rechner, transkribierst sie lokal mit Whisper und legst sie als Markdown in Obsidian ab.

[USB-Installer](https://mimopocket.com/) · [Druckdateien](hardware/) · [Erste Schritte](docs/) · [Desktop-App bauen](desktop/) · [Firmware](firmware/)

![Mimo Pocket in vier simulierten Displayansichten](firmware/Vorschau.png)

## In drei Schritten zum ersten Memo

1. **Vorbereiten** – Du brauchst das Waveshare ESP32-S3-Touch-LCD-1.46C mit 49-mm-Glas, eine FAT32-microSD und ein USB-C-Datenkabel. Lege die Karte vor dem Zusammenbau ein.
2. **Installieren** – Öffne [mimopocket.com](https://mimopocket.com/) in Chrome oder Edge am Rechner. Der USB-Installer lädt fertige Binärdateien. Sichere vorhandene Daten vor der Erstinstallation.
3. **Aufnehmen** – Tippe auf den orangefarbenen Kreis, sprich und stoppe mit dem Quadrat. Wähle einen Tag oder „Ohne Tag“. Nach dem Speichern schaltet sich der Rekorder ab.

## Im Repository

| Bereich | Inhalt |
| --- | --- |
| [hardware](hardware/) | Einzelne STLs, Druckplatten, CAD und Passprobe für R2 als Direktlinks |
| [firmware](firmware/) | ESP32-S3-Quellcode, Display, Audio, Stromversorgung und Updates |
| [web](web/) | Geräteoberfläche für den lokalen Sync |
| [desktop](desktop/) | Rust-App für Windows, Linux und macOS mit Bauanleitung |
| [companion](companion/) | Lokaler Python-Dienst für Bibliothek, Whisper und Obsidian |
| [scripts](scripts/) · [tests](tests/) | Build-Skripte und Tests |

## Nutzung

**Nur für den privaten Eigengebrauch.** Kein gewerblicher Einsatz, kein Verkauf und kein erneutes Hochladen der Modelle, auch in geänderter Form. Teile bitte den [Projektlink](https://mimopocket.com/). Es gelten die [Nutzungsbedingungen](LICENSE). Der Quellcode ist öffentlich einsehbar und steht unter einer eigenen, nicht kommerziellen Lizenz.

Der [ES8311-Treiber](firmware/MimoPocket/src/es8311/LICENSE-Apache-2.0.txt), [IBM Plex Mono](firmware/IBMPlexMono-OFL.txt) und [Space Grotesk](firmware/SpaceGrotesk-OFL.txt) behalten ihre jeweiligen Lizenzen.
