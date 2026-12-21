# Vom Rekorder in den Vault

1. **Verbinden** – Öffne am Mimo Pocket „Menü → Sync“. Verbinde den Computer mit dem angezeigten WLAN und öffne [192.168.4.1](http://192.168.4.1/). Richte auf der Geräteseite das Heimnetz ein. Wechsle am Rechner zurück ins Heimnetz.
2. **Synchronisieren** – Starte die [Desktop-App](../desktop/). Trage in den Einstellungen die auf dem Gerät angezeigte Heimnetzadresse und die Web-Zugangsdaten ein. Aktiviere die automatische Synchronisierung. WLAN läuft nur im Sync-Modus. Bei Verbindungsproblemen öffne Sync erneut und prüfe die Adresse.
3. **Transkribieren** – Richte [Whisper und FFmpeg](../desktop/#lokale-transkription) ein. Wähle die Sprache und aktiviere die automatische Transkription. Audio wird lokal verarbeitet. Optionale ChatGPT-Funktionen wie Zusammenfassungen übermitteln Text an den Dienst.
4. **Exportieren** – Wähle in den Einstellungen den Ordner deines Obsidian-Vaults und prüfe nach dem ersten Sync die Markdown-Notiz. Sichere die lokale Bibliothek und den Vault regelmäßig.

**Speicher freigeben** – Prüfe die lokale Kopie. Öffne auf der Geräteseite „Aufnahmen → Bearbeiten“, markiere einzelne Memos oder „Alle auswählen“ und bestätige die Anzahl. Das löscht nur die ausgewählten Aufnahmen und Tags auf der microSD.

## Firmware selbst bauen

Auf macOS oder Linux mit Arduino CLI, Python 3, Bash und rsync im Projektstamm ausführen. Für Windows kann der Build in WSL erfolgen.

```sh
index=https://espressif.github.io/arduino-esp32/package_esp32_index.json
arduino-cli core update-index --additional-urls "$index"
arduino-cli core install esp32:esp32@3.3.5 --additional-urls "$index"
arduino-cli lib install "GFX Library for Arduino@1.6.4" U8g2
bash scripts/build-round.sh
```

Das Skript bettet die Geräteoberfläche in den Sketch ein. In `build/round/` entstehen App, Partitionstabelle und Bootloader. Die einzelne `MimoPocket.ino.bin` reicht für die Erstinstallation nicht aus. Der [USB-Installer](https://mimopocket.com/) verwendet das veröffentlichte Binärpaket. Die Erstinstallation überschreibt interne Aufnahmen und Einstellungen. Sichere vorher alle Daten.

Für WLAN-Updates akzeptiert das Gerät nur signierte, neuere Releases. Der private Signaturschlüssel ist kein Bestandteil des Projekts. [Bedienung, Stromversorgung und Firmware-Details](../firmware/)
