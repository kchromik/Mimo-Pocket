# Mimo Pocket

Lokaler Sprachrekorder für Waveshare ESP32-S3-Touch-LCD-1.46, 1.46B und 1.46C mit rundem SPD2010-Touchdisplay (412 × 412), 16 MiB Flash und 8 MiB PSRAM. Die [Herstellerbeispiele](https://github.com/waveshareteam/ESP32-S3-Touch-LCD-1.46/tree/main/examples/arduino/examples/LVGL_Arduino) dokumentieren die Anschlüsse.

**Eine microSD-Karte ist erforderlich.** Die FAT32-Karte bei ausgeschaltetem Gerät vor dem Zusammenbau einlegen. Alle Aufnahmen liegen auf der Karte unter `/recordings`. Die Firmware formatiert keine Karte. Einstellungen und WLAN-Zugangsdaten bleiben im Gerät.

## Aufnahmen verwalten

Ab Version 1.0.2 auf der Konfigurationsseite **Aufnahmen → Bearbeiten** öffnen. Einzelne Memos markieren oder **Alle auswählen** drücken und die Anzahl vor dem Löschen prüfen. Der Rekorder entfernt nur die gewählten WAVs und deren Tags auf der microSD. Vorher ungesicherte Memos synchronisieren. Bei einer Unterbrechung die Liste neu laden. Bereits bestätigte Löschungen bleiben wirksam. Die lokale Bibliothek und die Obsidian-Dateien bleiben erhalten.

## Anzeige

![Start, Aufnahme mit Testsignal, Menü und Einstellungen](Vorschau.png)

Simulierte Anzeige mit Beispielwerten.

Die graue Scheibe mit dem orangefarbenen Kern startet die Aufnahme. Im Aufnahmemodus laufen die orangefarbenen Sekundenpunkte am Rand entlang. Die drei neuesten Balken und hohe Spitzen sind orange. Die Wellenform ist ein relativer Pegelverlauf. Orange Spitzen bedeuten nicht automatisch Übersteuerung.

Space Grotesk und IBM Plex Mono sind als geglättete Bitmap-Schriften in `firmware/MimoPocket/PanelFonts.h` eingebettet. Lizenztexte liegen unter `firmware/*-OFL.txt`. Bei Bedarf mit `python3 scripts/panel_fonts.py /Pfad/zu/Fonts` und Pillow neu erzeugen. Das Build braucht die installierten Schriftdateien nicht.

## Bedienung

1. **PWR** zum Einschalten drücken, BOOT dabei frei lassen. Bei dunklem Display einmal tippen oder eine Taste kurz drücken.
2. **Orangen Kreis in der Mitte** antippen oder **BOOT** drücken. Nach dem Ton sprechen. Der Rand zählt die Sekunden. Die Wellenform zeigt die letzten 1,7 Sekunden, der neueste Pegel steht rechts. Zum Speichern **das orange Quadrat unten** oder **BOOT** drücken. Nach dem Speichern prüft Mimo Pocket Dateilänge und WAV-Kopf und bietet acht Sekunden lang bis zu vier Tags an. Einen Tag oder **Ohne Tag** antippen, um direkt abzuschalten. Ohne Eingabe schaltet das Gerät nach Ablauf der Zeit ab. Bei einem Speicherfehler bleibt das Gerät zunächst an. Unter **Sync → Einstellungen → Tags nach der Aufnahme** im Browser eigene Tags eintragen oder alle Felder leeren und speichern, um die Abfrage abzuschalten.
3. **Wellensymbol links** oder **Menü → Aufnahmen** öffnet die Liste. Nach oben wischen zeigt die nächsten drei Memos, nach unten die vorherigen. Tags stehen in Orange unter der Uhrzeit. Einmal tippen spielt ein Memo ab. Zum Löschen den Eintrag gedrückt halten und bestätigen. Zeiten auf dem Gerät sind in UTC. Fehlt die Uhrzeit, erscheint die Memo-ID.
4. **Reglersymbol rechts** oder **Menü → Einstellungen** regelt Helligkeit und Lautstärke. Bei 0 % bleiben auch die Signaltöne aus.
5. **Menü → Sync** zeigt Netzwerkname und Passwort. Mit dem angezeigten WLAN verbinden und [192.168.4.1](http://192.168.4.1/) öffnen. Die Konfigurationsseite mit Space Grotesk und IBM Plex Mono läuft direkt auf dem Gerät. Sie lädt auch beide Schriften ohne Internet. Dort lassen sich Memos von der microSD abrufen und das Heimnetz einrichten.
6. Das Geräte-WLAN und die Heimnetzverbindung sind nur während **Sync** aktiv, auch am USB-Kabel. Zurück, ein lokaler Aufnahmestart oder fünf Minuten ohne laufende Aufnahme beenden Sync. Eine im Browser gestartete Aufnahme hält Sync bis zum Stopp offen. Nach dem Speichern im Browser schaltet das Gerät ebenfalls ab. Für einen späteren Download wieder einschalten und **Sync** öffnen.

Aufnahmeformat ist WAV, 16 kHz, Mono, 16 Bit. Eine Minute benötigt rund 1,92 MB.

### Speicher prüfen

Bei **microSD fehlt** oder **microSD prüfen** ausschalten und den Sitz der FAT32-Karte prüfen. Nach dem Einlegen neu starten. Ohne lesbare Karte sind Aufnahmen gesperrt. Menü und Sync bleiben zugänglich. Bei **microSD voll** zunächst Aufnahmen sichern und Platz auf der Karte schaffen. Der interne Flash dient nicht als Ausweichspeicher.

**Wechsel von einer älteren Firmware** Vor dem Update interne Memos über Sync sichern. Diese Version greift ausschließlich auf die microSD zu. Ein reguläres Update löscht oder verschiebt alte Aufnahmen nicht. Die Erstinstallation mit einem anderen Partitionslayout kann interne Daten löschen.

## Stromversorgung und Akkuanzeige

Im Leerlauf erlischt das Display nach 20 Sekunden. Bei Aufnahme oder Wiedergabe im Akkubetrieb dimmt es nach acht Sekunden. Die Option in **Einstellungen → Ausgabe** schaltet das Gerät im Akkubetrieb nach zwei Minuten Leerlauf außerhalb von Sync ab. Das Abschalten nach dem Speichern und der optionalen Tag-Auswahl gilt unabhängig von dieser Option.

Zum manuellen Ausschalten PWR etwa zwei Sekunden halten. Das Gerät beendet eine laufende Aufnahme, schließt die Speicher und setzt GPIO 7 auf LOW. Bei externer Versorgung bleibt die Platine unter Spannung. Der ESP32 geht dann in den Tiefschlaf. Zum Einschalten PWR drücken.

Das Akkusymbol zeigt auch am Kabel einen geschätzten Prozentwert aus der gefilterten Zellspannung an GPIO 8. Bei ungültigem Messwert erscheint `--%`. Am getesteten 1.46C lieferte der leere Akkuanschluss am USB-Rechner 4,244 bis 4,253 V. Ab 4,240 V zeigt die Firmware am USB-Rechner deshalb nach Bestätigung durch mehrere Messungen ebenfalls `--%` an, beim ersten Messwert sofort. Ohne verlässlichen Ausgangswert bleibt die Anzeige am USB-Rechner ab 4,180 V bei `--%`. Beim Anstecken bleibt eine vorhandene Schätzung bei einem Spannungssprung zunächst erhalten. Bei anhaltendem Anstieg wächst sie um höchstens einen Prozentpunkt pro Minute bis 99 %. Nach Trennen vom Rechner wird der Wert aus der Zellspannung neu geschätzt. Ein voller Akku kann im selben Spannungsbereich liegen. Ab 1.0.1 weckt der Anschluss an einen aktiven Rechner das Display im laufenden Betrieb. Der grüne Blitz erscheint beim nächsten Messzyklus auch bei gleichbleibender Spannung und unbekanntem Akkustand. Ein grünes Batteriesymbol samt grüner Prozentzahl weist zusätzlich auf einen möglichen Ladevorgang anhand der Spannung hin. An reinen Netzteilen kann der Blitz erst beim erkannten Spannungsanstieg erscheinen. Lastwechsel und die Zellkennlinie beeinflussen die Schätzung. Die Firmware kann weder den Ladestrom noch das Ladeende messen. Der Ladeausgang STAT ist laut [Waveshare-Schaltplan](https://files.waveshare.com/wiki/ESP32-S3-Touch-LCD-1.46/ESP32-S3-Touch-LCD-1.46.pdf#page=1) nur mit der LED verbunden.

**Vor dem Laden** den zulässigen Ladestrom des Akkus mit der konkreten Platine abgleichen. Der Schaltplan nennt 82 kΩ für R8. Dafür gibt das [ETA6098-Datenblatt](https://datasheet4u.com/pdf/1546051/ETA6098.pdf#page=2) typisch 2 A Schnellladestrom an. Das ist kein Messwert an diesem Gerät. Bei ungeklärter Eignung den Akku vor dem USB-Betrieb am stromlosen Gerät abstecken. Die Firmware hat keinen Einfluss auf die Ladeelektronik.

## Mikrofon und Audiotest

Das digitale Mikrofon sendet rechts in einem 32-Bit-I²S-Rahmen je Kanal. Die Firmware übernimmt den rechten Slot bei 16 kHz, skaliert den vorzeichenbehafteten Messwert wie in [Waveshares Referenztreiber](https://github.com/waveshareteam/ESP32-S3-Touch-LCD-1.46/blob/main/examples/esp-idf/ESP32-S3-Touch-LCD-1.46-Test/main/MIC_Driver/MIC_Speech.c) mit dem Faktor 1/16384 und begrenzt ihn nach einem Hochpass bei etwa 64 Hz auf den 16-Bit-Bereich. Der Hochpass entfernt Gleichanteile und reduziert tiefes Rumpeln. In den ersten 48 ms wird das Signal eingeblendet. Aufnahme und Wellenform verwenden dasselbe Mono-Signal. Der Lautsprecher bleibt bei 16 Bit Stereo.

USB-Befehl `A` im Bereitschaftsbild startet einen kurzen akustischen Mikrofontest bei eingeschaltetem Lautsprecher. Das Gerät spielt 1 kHz und 1,5 kHz und vergleicht den gemessenen Pegel beider Frequenzen mit den Ruhephasen davor und danach. `bin1000` und `bin1500` sollten beim jeweils passenden Ton deutlich ansteigen. `clip` zählt übersteuerte Samples, `bar` zeigt den letzten Ausschlag der Wellenform in Pixeln. Es werden nur Messwerte übertragen und keine Audiodateien geschrieben. Bei Lautstärke null bleibt der Test aus.

## Pegelanzeige

Die 53 Balken beruhen auf jeweils 512 Mono-Samples (32 ms). Pro Block werden Gleichanteil, Effektivwert und Spitzenwert berechnet. Die Darstellung gewichtet den Effektivwert mit 65 % und den Spitzenwert mit 35 % und skaliert das Ergebnis logarithmisch. Ein langsamerer Bildschirm überspringt bei Bedarf Zwischenbilder. Die Dauer des dargestellten Verlaufs bleibt gleich. Die Pegelberechnung beeinflusst weder die Audiodatei noch die Wiedergabelautstärke.

## Firmware

Arduino CLI, ESP32-Core 3.3.5, GFX Library for Arduino 1.6.4 und U8g2 installieren. Im Projektstamm `scripts/build-round.sh` starten. Das Build mit `MIMO_POCKET_ROUND=1` liegt in `build/round/`. Sketch und Binärdateien heißen `MimoPocket` und `MimoPocket.ino.bin`. Die Builds für 1,8 Zoll sind für diese Platine ungeeignet.

### Updates ab 1.0.0

Am Gerät **Menü → Sync** öffnen. Im Browser unter **Einstellungen → Firmware** die Version prüfen, eine neuere signierte `.mimo`-Datei wählen und **Installieren** drücken. Karte eingelegt lassen und während der Installation für stabile Stromversorgung sorgen. Im Akkubetrieb sind mindestens 30 % erforderlich. Nach dem Neustart mindestens fünf Sekunden warten und Sync erneut öffnen. Das Gerät startet mit ausgeschaltetem WLAN.

Die optionale Versionsprüfung ruft beim Öffnen der Einstellungen über den Browser `https://mimopocket.com/installer/ota.json` ab. Sie benötigt eine veröffentlichte Version und Internetzugang. Die manuelle Installation über das lokale Netz funktioniert offline. Die Einstellung gilt pro Browser und Adresse.

Die Firmware prüft Modell, höhere Versionsnummer und ECDSA-Signatur vor dem Schreiben. Zwei OTA-Slots und die USB-Basisversion ermöglichen einen Rückfall bei fehlgeschlagenem Start. Die Bestätigung erfolgt erst nach dem Starttest mit Touch, Mikrofon und microSD. Ein Firmwarewechsel verändert weder die microSD noch die NVS-Position. Vor der ersten Umstellung alte interne Memos sichern, da deren Bereich für OTA verwendet wird.

Für Releases `MIMO_RELEASE` in `RoundRelease.h` erhöhen (10000 entspricht 1.0.0), mit `bash scripts/build-round.sh` bauen und mit `python3 scripts/sign-round.py /Pfad/zum/privaten/Schlüssel` signieren. Privaten Schlüssel getrennt sichern und nie veröffentlichen. Mit `python3 tests/round_ota_test.py` prüfen. Der USB-Installer wählt die Basisversion bei 0x40000 durch Rücksetzen von otadata bei 0x7f0000. Nur die App zu schreiben reicht nach einem OTA-Update nicht aus.

USB-Konsole mit 115200 Baud. `D` meldet die Gerätebereitschaft und die Sensor-ID. Die Diagnose enthält auch den WLAN-Status, die Akkuspannung in Millivolt, den geschätzten Ladehinweis, den microSD-Status und den letzten Fehler. Im Leerlauf stehen Kapazität und Belegung in Byte unter `total` und `used`. `T` prüft die Signaltöne. `?` gibt die privaten WLAN-Zugangsdaten aus. `V` liefert nur im Bereitschaftsbild den monochromen Bildspeicher, 412 Zeilen à 52 Bytes nach der Kopfzeile MIMO412.

Die USB-Befehle `M` und `W` liefern aus der Bereitschaft eine Menüvorschau und eine Aufnahmeansicht mit synthetischem Testsignal. Das Mikrofon bleibt dabei aus. Der monochrome Export stellt auch graue Linien weiß dar.

Die seriellen Befehle `1` bis `4` liefern in Bereitschaft Farbansichten von Start, Aufnahme mit Testsignal, Menü und Einstellungen mit Beispielwerten. Nach `PANEL412` folgen Paare aus Lauflänge und RGB565-Farbe als je 16 Bit Little Endian bis 412 × 412 Pixel erreicht sind.
