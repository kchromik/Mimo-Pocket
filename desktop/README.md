# Mimo Pocket für den Desktop

Die Rust-App öffnet eine native WebView und startet den mitgelieferten Python-Dienst auf dem Rechner. Alle Befehle beginnen im Projektstamm. Installiere Git, Rust stable mit Cargo und Python 3.11. Prüfe mit `cargo --version` und `python3 --version` (Windows `python --version`).

```sh
git clone https://github.com/kchromik/Mimo-Pocket.git
cd Mimo-Pocket
```

## macOS

Installiere die Xcode Command Line Tools mit `xcode-select --install`.

```sh
bash desktop/build-macos.sh
open "desktop/target/Mimo Pocket.app"
```

Das lokal signierte App-Paket kannst du nach „Programme“ kopieren. Es braucht weiterhin Python auf dem Rechner. Erlaube den Zugriff auf das lokale Netzwerk und gegebenenfalls den Vault-Ordner.

## Windows

Installiere die Visual Studio Build Tools mit „Desktopentwicklung mit C++“ und Windows SDK, die MSVC-Toolchain von Rust und die WebView2 Runtime. In PowerShell ausführen.

```powershell
cargo build --locked --release --manifest-path desktop/Cargo.toml
.\desktop\target\release\mimo-pocket.exe
```

## Linux · Ubuntu 24.04

```sh
sudo apt update
sudo apt install build-essential pkg-config libgtk-3-dev libwebkit2gtk-4.1-dev libxdo-dev python3 python3-venv ffmpeg
cargo build --locked --release --manifest-path desktop/Cargo.toml
./desktop/target/release/mimo-pocket
```

Unter Linux und Windows den Projektordner behalten. Für eine separate Installation neben die ausführbare Datei auch die Ordner `companion/` und `web/fonts/` in dieser Struktur kopieren. Lege die Lizenztexte dazu.

## Lokale Transkription

Installiere FFmpeg und richte Whisper in einer Python-Umgebung ein. Unter Windows muss `ffmpeg.exe` über PATH erreichbar sein. Unter macOS geht das beispielsweise mit `brew install ffmpeg`.

```sh
python3 -m venv .venv
source .venv/bin/activate
python -m pip install openai-whisper
whisper --help
ffmpeg -version
```

Unter Windows die ersten beiden Zeilen durch `python -m venv .venv` und `.\.venv\Scripts\Activate.ps1` ersetzen. Starte die App aus dem aktivierten Terminal, auf dem Mac direkt mit `"desktop/target/Mimo Pocket.app/Contents/MacOS/MimoPocket"`. Für den Start per Doppelklick müssen Whisper und FFmpeg auch außerhalb der virtuellen Umgebung auffindbar sein.

Beim ersten Transkript lädt Whisper das Modell herunter. Standard ist small, bei bereits vorhandenem medium wird dieses verwendet. Mit `MIMO_POCKET_WHISPER_MODEL` lässt sich das Modell wählen. [Sync und Vault einrichten](../docs/)

## Speicherort

Beim Start aus dem Quellbaum liegen die Daten unter `data/library`, im eigenständigen App-Paket unter `~/Mimo Pocket/library` bzw. unter Windows in `%LOCALAPPDATA%\Mimo Pocket\library`. Mit `MIMO_LIBRARY` kannst du einen bestehenden Bibliotheksordner wählen. Nur eine Instanz gleichzeitig starten, da der lokale Dienst Port 8766 verwendet.
