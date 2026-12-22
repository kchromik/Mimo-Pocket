#!/usr/bin/env python3
"""Run the local Mimo Pocket library and sync with the recorder."""
import argparse
from datetime import date, datetime
import ipaddress
import json
import os
from http.client import HTTPException
from http.server import BaseHTTPRequestHandler, ThreadingHTTPServer
from pathlib import Path
import re
import shutil
from threading import Event, Lock, Thread
import time
import sys
from urllib.error import HTTPError, URLError
from urllib.parse import parse_qs, urlencode, urlsplit
from urllib.request import (build_opener, HTTPDigestAuthHandler, HTTPPasswordMgrWithDefaultRealm,
                            HTTPRedirectHandler, ProxyHandler, Request)
import wave
import webbrowser

from obsidian import export_notes
from providers import ProviderError, answer_question, chatgpt_login, chatgpt_status, summarize, transcribe, whisper_ready

DEVICE_ID = re.compile(r"[0-9a-f]{12}")
CLIP_ID = re.compile(r"[0-9]{10}-[0-9a-f]{8}")
LOCAL_NAME = re.compile(r"[a-z0-9](?:[a-z0-9-]{0,61}[a-z0-9])?\.local", re.I)
PRIVATE_NETWORKS = tuple(map(ipaddress.ip_network, ("10.0.0.0/8", "172.16.0.0/12", "192.168.0.0/16")))
SYNC_INTERVAL = 15
QUESTION_WORDS = set("aber alle auch dass eine einen einer eines habe hast kann kein kann man mein meine mir mich nach sind sollte über unter war waren welche welcher welches wenn wird wurde wurden wofür worum zusammenfassung aufnahmen notizen memos".split())


def vaults():
    """Suggest existing vaults without scanning the user's documents."""
    root = Path(os.environ.get("APPDATA") or Path.home()/".config")
    if sys.platform == "darwin":
        root = Path.home()/"Library/Application Support"
    try:
        index = json.loads((root/"obsidian/obsidian.json").read_text(encoding="utf-8"))
        return sorted({v["path"] for v in index["vaults"].values() if Path(v["path"]).is_dir()})
    except (OSError, ValueError, TypeError, KeyError, AttributeError):
        return []


class LibraryError(Exception):
    pass


def device_host(value):
    if not isinstance(value, str):
        raise LibraryError("Gib die Heimnetzadresse von Mimo Pocket ein.")
    url = urlsplit(value.strip() if "://" in value else "http://" + value.strip())
    if url.scheme != "http" or not url.hostname or url.netloc.lower() != url.hostname.lower() or (
        url.path not in ("", "/") or url.query or url.fragment
    ):
        raise LibraryError("Verwende die .local-Adresse oder die IP vom Gerätedisplay.")
    host = url.hostname.lower()
    if LOCAL_NAME.fullmatch(host):
        return host
    try:
        address = ipaddress.ip_address(host)
        if any(address in network for network in PRIVATE_NETWORKS):
            return host
    except ValueError:
        pass
    raise LibraryError("Verwende die .local-Adresse oder eine IP aus deinem Heimnetz.")


class NoRedirect(HTTPRedirectHandler):
    def redirect_request(self, *args, **kwargs):
        return None


class Recorder:
    def __init__(self, host, username="", password=""):
        self.base = "http://" + device_host(host)
        handlers = [ProxyHandler({}), NoRedirect()]
        if username and password:
            credentials = HTTPPasswordMgrWithDefaultRealm()
            credentials.add_password("Mimo Pocket", self.base, username, password)
            handlers.append(HTTPDigestAuthHandler(credentials))
        self.http = build_opener(*handlers)

    def open(self, path, fields=None, method=None):
        request = self.base + path if fields is None else Request(
            self.base + path, data=urlencode(fields).encode(), method=method, headers={"X-Mimo-Pocket-Request": "1"})
        try:
            return self.http.open(request, timeout=18)
        except HTTPError as error:
            if error.code == 401:
                raise LibraryError("Der Rekorder verlangt eine Web-Anmeldung. Prüfe die Zugangsdaten in den Einstellungen.") from error
            if error.code == 409:
                raise LibraryError("Mimo Pocket nimmt gerade auf. Der Sync versucht es erneut.") from error
            raise LibraryError(f"Mimo Pocket meldet HTTP {error.code}.") from error
        except (URLError, OSError) as error:
            raise LibraryError("Mimo Pocket ist gerade nicht erreichbar.") from error

    def json(self, path, fields=None):
        with self.open(path, fields) as response:
            return json.load(response)


def write_atomic(path, data):
    temporary = path.with_suffix(path.suffix + ".part")
    try:
        with temporary.open("wb") as output:
            output.write(data)
        temporary.replace(path)
    finally:
        temporary.unlink(missing_ok=True)


def json_bytes(value):
    return json.dumps(value, ensure_ascii=False).encode("utf-8")


def inspect_audio(path):
    with wave.open(str(path), "rb") as audio:
        if (audio.getframerate(), audio.getnchannels(), audio.getsampwidth()) != (16000, 1, 2):
            raise LibraryError("Die Aufnahme hat ein unbekanntes Audioformat.")
        frames = audio.getnframes()
        if not frames or path.stat().st_size - 44 not in (2 * frames, 2 * frames + 1):
            raise LibraryError("Die WAV-Datei ist unvollständig.")
        return frames * 1000 // audio.getframerate()


class Library:
    def __init__(self, directory):
        self.directory = directory
        directory.mkdir(parents=True, exist_ok=True)
        self.settings_path = directory / "settings.json"
        self.settings = json.loads(self.settings_path.read_text()) if self.settings_path.exists() else {}
        if not self.settings.get("username"):
            self.settings.pop("password", None)
        for key in ("scribe", "openai", "speech"):
            self.settings.pop(key, None)
        self.settings_lock = Lock()
        self.login_lock = Lock()
        self.chatgpt = chatgpt_status()
        self.sync_lock = Lock()
        self.preview_cache = {}
        self.jobs_lock = Lock()
        self.tags_lock = Lock()
        self.question_lock = Lock()
        self.transcription_lock = Lock()
        self.jobs = {}
        self.processing_wake = Event()
        self.obsidian_wake = Event()
        self.obsidian_state = {}
        self.sync_state = {"state": "idle", "message": "", "at": None}
        self.device_state = {}

    def path(self, key, ending=".wav"):
        parts = key.split("/") if isinstance(key, str) else ()
        if len(parts) != 2 or not DEVICE_ID.fullmatch(parts[0]) or not CLIP_ID.fullmatch(parts[1]):
            raise LibraryError("Aufnahme nicht gefunden.")
        return self.directory / parts[0] / (parts[1] + ending)

    def saved_job(self, key):
        try:
            value = json.loads(self.path(key, ".processing.json").read_text(encoding="utf-8"))
            return value if isinstance(value, dict) else {}
        except (OSError, ValueError):
            return {}

    def memo_preview(self, key):
        try:
            with self.path(key, ".summary.md").open(encoding="utf-8") as summary:
                for _ in range(10):
                    line = summary.readline(320).strip()
                    if line and not line.startswith("#"):
                        return line.lstrip("-* ").replace("**", "")[:140]
        except (OSError, UnicodeError):
            pass
        try:
            result = json.loads(self.path(key, ".transcript.json").read_text(encoding="utf-8"))
            return " ".join(result["text"][:180].split())[:140]
        except (OSError, ValueError, KeyError, TypeError):
            return ""

    def speech_uncertain(self, key):
        try:
            path = self.path(key, ".transcript.json")
            if not path.exists():
                return False
            segments = json.loads(path.read_text(encoding="utf-8")).get("segments", [])
            return bool(segments) and all(seg.get("no_speech_prob", 0) >= .7 for seg in segments)
        except (OSError, ValueError, TypeError, AttributeError):
            return False

    def record(self, key):
        audio = self.path(key)
        if not audio.is_file():
            raise LibraryError("Aufnahme nicht gefunden.")
        with self.jobs_lock:
            job = self.jobs.get(key) or self.saved_job(key)
        timestamp = int(audio.stem[:10])
        versions = tuple(p.stat().st_mtime_ns if p.exists() else None for p in
                         (self.path(key, ".transcript.json"), self.path(key, ".summary.md")))
        cached = self.preview_cache.get(key)
        if not cached or cached[0] != versions:
            cached = (versions, self.memo_preview(key), self.speech_uncertain(key))
            self.preview_cache[key] = cached
        return {
            "importedAt": audio.stat().st_mtime,
            "createdAt": timestamp or None, "preview": cached[1],
            "key": key, "id": audio.stem, "ms": inspect_audio(audio), "job": job, "tags": self.tags(key),
            "uncertain": cached[2],
            "transcribed": self.path(key, ".transcript.json").is_file(),
            "summarized": self.path(key, ".summary.md").is_file(),
        }

    def tags(self, key):
        try:
            tags = json.loads(self.path(key, ".tags.json").read_text(encoding="utf-8"))
        except (OSError, ValueError):
            return []
        return [tag for tag in tags if isinstance(tag, str)] if isinstance(tags, list) else []

    def set_tags(self, key, tags):
        if not self.path(key).is_file():
            raise LibraryError("Aufnahme nicht gefunden.")
        if not isinstance(tags, list) or len(tags) > 12:
            raise LibraryError("Du kannst bis zu zwölf Tags speichern.")
        cleaned = {}
        for tag in tags:
            if not isinstance(tag, str) or not 1 <= len(tag.strip()) <= 36 or not tag.isprintable():
                raise LibraryError("Ein Tag braucht 1 bis 36 Zeichen.")
            tag = tag.strip()
            cleaned.setdefault(tag.casefold(), tag)
        with self.tags_lock:
            write_atomic(self.path(key, ".tags.json"), json_bytes(list(cleaned.values())))
        self.obsidian_wake.set()
        return self.tags(key)

    def import_recorder_tag(self, key, tag):
        if not isinstance(tag, str) or not 1 <= len(tag) <= 16 or not tag.isprintable():
            return
        marker = self.path(key, ".device-tag")
        with self.tags_lock:
            if marker.is_file():
                return
            tags = self.tags(key)
            if all(value.casefold() != tag.casefold() for value in tags):
                if len(tags) == 12:
                    return
                write_atomic(self.path(key, ".tags.json"), json_bytes([*tags, tag]))
            write_atomic(marker, tag.encode("utf-8"))
        self.obsidian_wake.set()

    def search(self, query, day=""):
        if not isinstance(query, str) or len(query) > 180:
            raise LibraryError("Der Suchtext darf höchstens 180 Zeichen haben.")
        if not isinstance(day, str) or (day and not re.fullmatch(r"\d{4}-\d{2}-\d{2}", day)):
            raise LibraryError("Das gewählte Datum ist ungültig.")
        try:
            selected_day = date.fromisoformat(day) if day else None
        except ValueError as error:
            raise LibraryError("Das gewählte Datum ist ungültig.") from error
        terms = query.casefold().split()
        result = []
        for clip in self.records():
            stamp = datetime.fromtimestamp(clip["createdAt"] or clip["importedAt"])
            if selected_day and stamp.date() != selected_day:
                continue
            parts = [clip["id"], *clip["tags"]]
            parts.extend([stamp.strftime("%d.%m.%Y %H:%M:%S"), stamp.strftime("%d.%m.%Y, %H:%M:%S"),
                              stamp.strftime("%Y-%m-%d")])
            if not clip["createdAt"]:
                parts.append("Importiert Datum unbekannt")
            try:
                if clip["transcribed"]:
                    text = json.loads(self.path(clip["key"], ".transcript.json").read_text(encoding="utf-8"))["text"]
                    if isinstance(text, str):
                        parts.append(text)
                if clip["summarized"]:
                    parts.append(self.path(clip["key"], ".summary.md").read_text(encoding="utf-8"))
            except (OSError, ValueError, KeyError, TypeError):
                pass
            index = " ".join(parts).casefold()
            if all(term in index for term in terms):
                result.append(clip["key"])
        return result

    def records(self):
        indexed = []
        for child in self.directory.iterdir():
            if not child.is_dir() or not DEVICE_ID.fullmatch(child.name):
                continue
            for audio in child.glob("*.wav"):
                if CLIP_ID.fullmatch(audio.stem):
                    try:
                        indexed.append(self.record(child.name + "/" + audio.stem))
                    except (OSError, LibraryError, wave.Error, EOFError):
                        continue
        return sorted(indexed, key=lambda c: (c["createdAt"] or c["importedAt"], c["importedAt"]), reverse=True)

    def detail(self, key):
        clip = self.record(key)
        if clip["transcribed"]:
            clip["transcript"] = json.loads(self.path(key, ".transcript.json").read_text()).get("text")
        if clip["summarized"]:
            clip["summary"] = self.path(key, ".summary.md").read_text()
        return clip

    def check_chatgpt(self):
        with self.login_lock:
            if self.chatgpt != "connecting":
                self.chatgpt = chatgpt_status()
        return self.chatgpt

    def start_chatgpt_login(self):
        with self.login_lock:
            if self.chatgpt == "connecting":
                return
            self.chatgpt = chatgpt_status()
            if self.chatgpt == "connected":
                return
            if self.chatgpt == "missing":
                raise LibraryError("Installiere Codex CLI auf dem Bibliotheksrechner.")
            self.chatgpt = "connecting"
        Thread(target=self.finish_chatgpt_login, daemon=True).start()

    def finish_chatgpt_login(self):
        status = chatgpt_login()
        with self.login_lock:
            self.chatgpt = status
        self.processing_wake.set()

    def configuration(self):
        return {
            "host": self.settings.get("host", ""),
            "paired": bool(self.settings.get("host")),
            "username": self.settings.get("username", ""),
            "login": bool(self.settings.get("username") and self.settings.get("password")),
            "auto": self.settings.get("auto", True),
            "autoProcess": self.settings.get("autoProcess", True),
            "language": self.settings.get("language","de"),
            "autoSummarize": self.settings.get("autoSummarize", False),
            "obsidianPath": self.settings.get("obsidianPath", ""),
            "chatgpt": self.chatgpt,
            "whisper": whisper_ready(),
        }

    def configure(self, payload):
        with self.settings_lock:
            config = self.settings.copy()
            host = device_host(payload["host"]) if payload.get("host") else ""
            username = password = ""
            if host and payload.get("login") is True:
                username = payload.get("username")
                password = payload.get("password")
                if password == "" and host == config.get("host") and username == config.get("username"):
                    password = config.get("password")
                if (not isinstance(username, str) or not re.fullmatch(r"[A-Za-z0-9._-]{1,32}", username)
                        or not isinstance(password, str) or not re.fullmatch(r"[ -~]{8,64}", password)):
                    raise LibraryError("Gib den Benutzernamen und das Passwort der Mimo-Pocket-Weboberfläche ein.")
            config.update(host=host, username=username, password=password, auto=payload.get("auto") is True)
            if "language" in payload:
                if payload["language"] not in ("de","en","auto"):
                    raise LibraryError("Unbekannte Sprache.")
                config["language"] = payload["language"]
            if "obsidianPath" in payload:
                path = payload["obsidianPath"]
                if not isinstance(path, str) or len(path) > 1000 or "\0" in path:
                    raise LibraryError("Gib einen gültigen Obsidian-Ordner an.")
                folder = Path(path.strip()).expanduser() if path.strip() else None
                if folder and folder.is_absolute() and folder.name == "Mimo Pocket" and str(folder.parent) in vaults():
                    folder.mkdir(exist_ok=True)
                if folder and (not folder.is_absolute() or not folder.is_dir()):
                    raise LibraryError("Wähle einen vorhandenen Obsidian-Ordner mit absolutem Pfad.")
                config["obsidianPath"] = str(folder.resolve()) if folder else ""
            if "autoSummarize" in payload:
                config["autoSummarize"] = payload["autoSummarize"] is True
            if "autoProcess" in payload:
                config["autoProcess"] = payload["autoProcess"] is True
            write_atomic(self.settings_path, json_bytes(config))
            self.settings = config
        self.processing_wake.set()
        self.obsidian_wake.set()

    def obsidian(self):
        folder = self.settings.get("obsidianPath")
        if not folder:
            return {"state": "off"}
        state = self.obsidian_state
        return state if state.get("folder") == folder else {"state": "waiting"}

    def export_automatically(self):
        while True:
            self.obsidian_wake.wait(timeout=SYNC_INTERVAL)
            self.obsidian_wake.clear()
            folder = self.settings.get("obsidianPath")
            if not folder:
                continue
            try:
                path = Path(folder)
                if not path.is_dir():
                    raise OSError()
                counts = export_notes(self, path)
                self.obsidian_state = {"state": "ready", "folder": folder, **counts}
            except (OSError, ValueError):
                self.obsidian_state = {"state": "error", "folder": folder}

    def device(self):
        device = self.device_state
        if not device or device.get("host") != self.settings.get("host"):
            return {"online": False}
        at = device["at"]
        return {**device, "online": device["online"] and time.time() - at < 2 * SYNC_INTERVAL}

    def device_output(self, fields=None):
        config = self.settings
        if not config.get("host"):
            raise LibraryError("Verbinde zuerst deinen Rekorder in den Einstellungen.")
        if fields is not None:
            ranges = {"brightness": (10, 100), "volume": (0, 100), "batteryStandby": (0, 1)}
            if not fields or any(name not in ranges or type(value) is not int or
                                 not ranges[name][0] <= value <= ranges[name][1]
                                 for name, value in fields.items()):
                raise LibraryError("Die Geräteeinstellung ist ungültig.")
        return Recorder(config["host"], config.get("username", ""), config.get("password", "")).json("/api/output", fields)

    def device_library(self, selection=None):
        # This path never unlinks a local file. DELETE is sent only to a compatible recorder.
        if not self.sync_lock.acquire(blocking=False):
            raise LibraryError("Synchronisierung läuft noch. Bitte kurz warten.")
        try:
            config = self.settings
            recorder = Recorder(config.get("host", ""), config.get("username"), config.get("password"))
            status = recorder.json("/api/status")
            device, rev = status.get("deviceId"), status.get("revision")
            if (not isinstance(device, str) or not DEVICE_ID.fullmatch(device) or type(rev) is not int
                    or not status.get("sd") or not status.get("storageReady") or not status.get("syncMode")
                    or any(status.get(k) for k in ("playing", "tagging", "recording"))):
                raise LibraryError("Sync öffnen und Aufnahme oder Wiedergabe beenden.")
            rows = recorder.json("/api/recordings")
            if not isinstance(rows, list) or not all(isinstance(row, dict) and isinstance(row.get("id"),str)
                                                    and CLIP_ID.fullmatch(row["id"]) for row in rows):
                raise LibraryError("Ungültige Aufnahmeliste.")
            if selection is None:
                # Prefer the same fallback as the library, including before the next automatic sync.
                for row in rows:
                    audio = self.path(device + "/" + row["id"])
                    if audio.is_file():
                        row["importedAt"] = audio.stat().st_mtime
                rows.reverse()
                rows.sort(key=lambda r: int(r["id"][:10]) or r.get("importedAt", float("inf")), reverse=True)
                return {"device":device, "revision":rev, "rows":rows}
            ids = selection.get("ids")
            if (selection.get("device") != device or selection.get("revision") != rev
                    or not isinstance(ids, list) or not ids or not all(isinstance(i,str) for i in ids)
                    or len(set(ids)) != len(ids) or not set(ids).issubset({row["id"] for row in rows})):
                raise LibraryError("Die Auswahl ist nicht mehr aktuell. Liste neu laden.")
            if recorder.json("/api/output").get("release",0)<10002:
                raise LibraryError("Bitte zuerst Firmware 1.0.2 installieren.")
            for i, clip_id in enumerate(ids):
                query = urlencode(dict(id=clip_id, device=device, rev=(rev+i)&0xffffffff, sd=1))
                try:
                    with recorder.open("/api/audio?"+query, {}, method="DELETE") as reply:
                        if reply.status != 200 or json.load(reply) != {}:
                            raise LibraryError("Löschen fehlgeschlagen.")
                except (LibraryError, OSError, HTTPException, ValueError) as error:
                    raise LibraryError(f"{i} von {len(ids)} Löschungen bestätigt. Bitte Liste neu laden.") from error
            return {"removed":len(ids)}
        finally:
            self.sync_lock.release()

    def download(self, recorder, key):
        destination = self.path(key)
        destination.parent.mkdir(exist_ok=True)
        temporary = destination.with_suffix(".wav.part")
        try:
            with recorder.open("/api/audio?id=" + destination.stem) as response:
                expected = int(response.headers.get("Content-Length") or 0)
                if response.status != 200 or expected <= 44 or expected > 0xffffffff:
                    raise LibraryError("Mimo Pocket hat eine ungültige Aufnahmedatei geliefert.")
                with temporary.open("wb") as target:
                    shutil.copyfileobj(response, target, 128 * 1024)
            if temporary.stat().st_size != expected:
                raise LibraryError("Die Verbindung wurde beim Kopieren unterbrochen.")
            inspect_audio(temporary)
            temporary.replace(destination)
            self.processing_wake.set()
            self.obsidian_wake.set()
        finally:
            temporary.unlink(missing_ok=True)

    def sync(self):
        if not self.sync_lock.acquire(blocking=False):
            return
        contacted = False
        config = self.settings
        try:
            if not config.get("host"):
                return
            self.sync_state = {"state": "running", "message": "Aufnahmen werden synchronisiert …", "at": self.sync_state["at"]}
            recorder = Recorder(config["host"], config.get("username", ""), config.get("password", ""))
            state = recorder.json("/api/status")
            device = state.get("deviceId", "")
            if not isinstance(device, str) or not DEVICE_ID.fullmatch(device):
                raise LibraryError("Der Rekorder benötigt die Firmware mit der Sync-Funktion.")
            self.device_state = {"host": config["host"], "id": device, "online": True, "at": int(time.time()),
                                 "battery": state.get("battery") or {}, "used": state.get("used", 0),
                                 "total": state.get("total", 0), "recording": bool(state.get("recording")),
                                 "sd": bool(state.get("sd")), "fault": state.get("fault") or ""}
            contacted = True
            if type(state.get("epoch")) is int:
                now = int(time.time())
                if abs(state["epoch"] - now) > 3:
                    try:
                        recorder.json("/api/clock", {"epoch": now})
                    except LibraryError:
                        pass  # Transfers can proceed if clock synchronization is unavailable.
            if state.get("tagging"):
                self.sync_state = {**self.sync_state, "state": "waiting", "message": "Wartet auf die Tag-Auswahl am Rekorder."}
                return
            if state.get("recording"):
                self.sync_state = {**self.sync_state, "state": "waiting", "message": "Mimo Pocket nimmt auf. Der Sync wartet."}
                return
            added = 0
            # FAT can reuse directory slots after deletion. Download in save order
            # so import times preserve the order of undated clips within a batch.
            rows = recorder.json("/api/recordings")
            if not isinstance(rows, list) or not all(isinstance(r, dict) for r in rows):
                raise LibraryError("Ungültige Aufnahmeliste.")
            for entry in sorted(rows, key=lambda r: r["sequence"] if type(r.get("sequence")) is int else 0):
                clip_id = entry.get("id", "")
                if not CLIP_ID.fullmatch(clip_id):
                    continue
                key = device + "/" + clip_id
                if not self.path(key).exists():
                    self.download(recorder, key)
                    added += 1
                self.import_recorder_tag(key, entry.get("tag"))
            message = "Aufnahmen sind aktuell." if not added else f"Neu synchronisiert: {added}"
            self.sync_state = {"state": "ready", "message": message, "at": int(time.time())}
        except (LibraryError, OSError, HTTPException, ValueError, EOFError, wave.Error) as error:
            if not contacted and self.device_state and self.device_state.get("host") == config.get("host"):
                self.device_state = {**self.device_state, "online": False}
            self.sync_state = {**self.sync_state, "state": "error",
                               "message": str(error) if isinstance(error, LibraryError) else "Sync unterbrochen. Mimo Pocket versucht es erneut."}
        finally:
            self.sync_lock.release()

    def trigger_sync(self):
        Thread(target=self.sync, daemon=True).start()

    def supervise(self):
        while True:
            if self.settings.get("host") and self.settings.get("auto", True):
                self.sync()
            time.sleep(SYNC_INTERVAL)

    def ask(self, question, history=()):
        if not isinstance(question, str) or not 3 <= len(question.strip()) <= 450:
            raise LibraryError("Gib eine Frage mit 3 bis 450 Zeichen ein.")
        if not isinstance(history, (list, tuple)) or len(history) > 8 or any(
            not isinstance(turn, dict) or turn.get("role") not in ("user", "assistant")
            or not isinstance(turn.get("text"), str) or len(turn["text"]) > 1600
            for turn in history
        ):
            raise LibraryError("Der bisherige Chatverlauf ist ungültig.")
        if self.check_chatgpt() != "connected":
            raise LibraryError("Verbinde ChatGPT in den Einstellungen der Bibliothek.")
        if not self.question_lock.acquire(blocking=False):
            raise LibraryError("Die vorherige Frage wird noch beantwortet.")
        try:
            recent = [turn["text"] for turn in history if turn["role"] == "user"][-2:]
            excerpts = self.find_excerpts(question, recent)
            if not excerpts:
                raise LibraryError("Erstelle zuerst ein Transkript in der Bibliothek.")
            sources = [{"key": item["key"], "id": item["id"], "number": i}
                       for i, item in enumerate(excerpts, 1)]
            context = [{"quelle": i, "text": item["text"]} for i, item in enumerate(excerpts, 1)]
            dialog = [{"role": turn["role"], "text": turn["text"]} for turn in history]
            answer = answer_question(question.strip(), context, dialog)
            return {"answer": answer, "sources": sources}
        finally:
            self.question_lock.release()

    def find_excerpts(self, question, previous=()):
        def terms(text):
            return set(re.findall(r"[^\W_]{3,}", text.casefold())) - QUESTION_WORDS

        keywords = terms(question)
        context = terms(" ".join(previous)) - keywords
        candidates = []
        recent = []
        for clip in self.records():
            if not clip["transcribed"]:
                continue
            try:
                transcript = json.loads(self.path(clip["key"], ".transcript.json").read_text())["text"]
            except (OSError, ValueError, KeyError, TypeError):
                continue
            if not isinstance(transcript, str) or not transcript.strip():
                continue
            words = transcript.split()
            for offset in range(0, len(words), 110):
                chunk = " ".join(words[offset:offset + 135])[:1600]
                item = {"key": clip["key"], "id": clip["id"], "text": chunk}
                words_in_chunk = terms(chunk)
                if offset == 0:
                    words_in_chunk |= terms(" ".join(clip["tags"]))
                score = 3 * len(keywords & words_in_chunk) + len(context & words_in_chunk)
                if score:
                    candidates.append((score, item))
                if offset == 0 and len(recent) < 6:
                    recent.append(item)

        candidates.sort(key=lambda entry: entry[0], reverse=True)
        selected = []
        counts = {}
        for _, item in candidates:
            key = item["key"]
            if counts.get(key, 0) >= 2:
                continue
            counts[key] = counts.get(key, 0) + 1
            selected.append(item)
            if len(selected) == 6:
                break
        return selected or recent

    def process_automatically(self):
        while True:
            self.processing_wake.wait(timeout=SYNC_INTERVAL)
            self.processing_wake.clear()
            if not self.settings.get("autoProcess", True):
                continue
            can_transcribe = whisper_ready()
            can_summarize = self.settings.get("autoSummarize", False) and self.check_chatgpt() == "connected"
            for clip in sorted(self.records(), key=lambda item: item["transcribed"]):
                if not self.settings.get("autoProcess", True):
                    break
                job = clip["job"]
                if job.get("running") or job.get("noSpeech"):
                    continue
                if not clip["transcribed"] and can_transcribe:
                    operation = "transcribe"
                elif clip["transcribed"] and not clip["summarized"] and can_summarize:
                    operation = "summarize"
                else:
                    continue
                if job.get("operation") == operation and job.get("retryAt", 0) > time.time():
                    continue
                try:
                    self.start_job(clip["key"], operation, automatic=True)
                except (LibraryError, OSError, ValueError, KeyError, EOFError, wave.Error):
                    # A manual request may have claimed the memo since the scan.
                    continue
                # After each memo, rescan to include new downloads and the completed transcript.
                self.processing_wake.set()
                break

    def run_job(self, key, operation, attempt):
        state = {}
        try:
            if operation == "transcribe":
                with self.transcription_lock:
                    result = transcribe(self.path(key),self.settings.get("language","de"))
                write_atomic(self.path(key, ".transcript.json"), json_bytes(result))
                if not result["text"].strip():
                    state = {"noSpeech": True}
            else:
                transcript = json.loads(self.path(key, ".transcript.json").read_text())["text"]
                result = summarize(transcript)
                write_atomic(self.path(key, ".summary.md"), result.encode("utf-8"))
        except (ProviderError, OSError, ValueError, KeyError, EOFError, HTTPException) as error:
            delay = min(60 * 2 ** min(attempt - 1, 6), 3600)
            state = {"operation": operation, "attempt": attempt, "retryAt": int(time.time()) + delay,
                     "error": str(error) if isinstance(error, ProviderError)
                     else "Die Verarbeitung konnte nicht abgeschlossen werden."}
        with self.jobs_lock:
            try:
                metadata = self.path(key, ".processing.json")
                if state:
                    write_atomic(metadata, json_bytes(state))
                else:
                    metadata.unlink(missing_ok=True)
                self.jobs.pop(key, None)
            except OSError:
                # Keep the retry state in memory if storage is temporarily unavailable.
                self.jobs[key] = state
        self.processing_wake.set()
        self.obsidian_wake.set()

    def start_job(self, key, operation, automatic=False):
        clip = self.record(key)
        if operation == "summarize" and not clip["transcribed"]:
            raise LibraryError("Erstelle zuerst ein Transkript.")
        if operation == "transcribe" and not whisper_ready():
            raise LibraryError("Installiere OpenAI Whisper und FFmpeg auf dem Bibliotheksrechner.")
        if operation == "summarize" and not automatic and self.check_chatgpt() != "connected":
            raise LibraryError("Verbinde ChatGPT in den Einstellungen der Bibliothek.")
        with self.jobs_lock:
            job = self.jobs.get(key) or self.saved_job(key)
            if job.get("running"):
                raise LibraryError("Die Aufnahme wird bereits verarbeitet.")
            ending = ".transcript.json" if operation == "transcribe" else ".summary.md"
            if self.path(key, ending).is_file():
                raise LibraryError("Das Ergebnis ist bereits in der Bibliothek.")
            if operation == "summarize":
                transcript = json.loads(self.path(key, ".transcript.json").read_text())["text"]
                if not isinstance(transcript, str) or not transcript.strip():
                    write_atomic(self.path(key, ".processing.json"), json_bytes({"noSpeech": True}))
                    raise LibraryError("Das Transkript enthält keinen erkannten Text.")
            attempt = job.get("attempt", 0) + 1 if job.get("operation") == operation else 1
            self.jobs[key] = {"running": operation}
        if automatic:
            self.run_job(key, operation, attempt)
        else:
            Thread(target=self.run_job, args=(key, operation, attempt), daemon=True).start()


class Handler(BaseHTTPRequestHandler):
    def __init__(self, *args, library, **kwargs):
        self.library = library
        super().__init__(*args, **kwargs)

    def local_host(self):
        host = self.headers.get("Host")
        port = self.server.server_address[1]
        return host if host in (f"localhost:{port}", f"127.0.0.1:{port}") else None

    def respond(self, status, body, content_type="application/json; charset=utf-8"):
        if not isinstance(body, bytes):
            body = json_bytes(body)
        self.send_response(status)
        self.send_header("Content-Type", content_type)
        self.send_header("Content-Length", str(len(body)))
        self.send_header("Cache-Control", "no-store")
        self.send_header("X-Content-Type-Options", "nosniff")
        self.send_header("X-Frame-Options", "DENY")
        self.end_headers()
        if self.command != "HEAD":
            self.wfile.write(body)

    def serve_audio(self, key, download):
        path = self.library.path(key)
        if not path.is_file():
            raise LibraryError("Aufnahme nicht gefunden.")
        size = path.stat().st_size
        start, end = 0, size - 1
        header = self.headers.get("Range")
        if header:
            match = re.fullmatch(r"bytes=([0-9]*)-([0-9]*)", header)
            if match and len(header) > 32:
                match = None
            if match and match[1]:
                start = int(match[1])
                end = min(end, int(match[2])) if match[2] else end
            elif match and match[2]:
                start = max(0, size - int(match[2]))
            if not match or (not match[1] and not match[2]) or not 0 <= start <= end < size:
                self.send_response(416)
                self.send_header("Content-Range", f"bytes */{size}")
                self.send_header("Content-Length", "0")
                self.end_headers()
                return
        remaining = end - start + 1
        self.send_response(206 if header else 200)
        self.send_header("Content-Type", "audio/wav")
        self.send_header("Content-Length", str(remaining))
        self.send_header("Accept-Ranges", "bytes")
        self.send_header("Cache-Control", "no-store")
        if header:
            self.send_header("Content-Range", f"bytes {start}-{end}/{size}")
        if download:
            self.send_header("Content-Disposition", f'attachment; filename="{path.name}"')
        self.end_headers()
        if self.command == "HEAD":
            return
        with path.open("rb") as file:
            file.seek(start)
            while remaining:
                data = file.read(min(128 * 1024, remaining))
                if not data:
                    break
                self.wfile.write(data)
                remaining -= len(data)

    def do_HEAD(self):
        self.do_GET()

    def do_GET(self):
        if not self.local_host():
            self.respond(403, {"error": "Öffne die Bibliothek über localhost."})
            return
        url = urlsplit(self.path)
        args = parse_qs(url.query)
        key = args.get("key", [""])[0]
        try:
            if url.path == "/":
                page = Path(__file__).with_name("dashboard.html").read_bytes()
                self.respond(200, page, "text/html; charset=utf-8")
            elif url.path in ("/fonts/space.woff2", "/fonts/plex.woff2"):
                self.respond(200, (Path(__file__).resolve().parents[1]/"web"/url.path[1:]).read_bytes(), "font/woff2")
            elif url.path == "/api/vaults":
                self.respond(200, {"vaults": vaults()})
            elif url.path == "/api/library":
                self.respond(200, {"clips": self.library.records(), "sync": self.library.sync_state,
                                   "config": self.library.configuration(), "device": self.library.device(),
                                   "obsidian": self.library.obsidian()})
            elif url.path == "/api/device/output":
                try:
                    self.respond(200, self.library.device_output())
                except (LibraryError, OSError, ValueError, HTTPException) as error:
                    self.respond(502, {"error": str(error) if isinstance(error, LibraryError)
                                       else "Geräteeinstellungen sind gerade nicht erreichbar."})
            elif url.path == "/api/chatgpt-status":
                self.respond(200, {"chatgpt": self.library.check_chatgpt()})
            elif url.path == "/api/clip":
                self.respond(200, self.library.detail(key))
            elif url.path == "/api/audio":
                self.serve_audio(key, "download" in args)
            else:
                self.respond(404, {"error": "Seite nicht gefunden."})
        except (BrokenPipeError, ConnectionResetError):
            pass
        except (LibraryError, FileNotFoundError, wave.Error, EOFError):
            self.respond(404, {"error": "Aufnahme nicht gefunden."})

    def do_POST(self):
        host = self.local_host()
        if not host or self.headers.get("Origin") != "http://" + host or self.headers.get("X-Mimo-Pocket-Request") != "1":
            self.respond(403, {"error": "Lokale Anfrage wurde abgewiesen."})
            return
        try:
            length = int(self.headers.get("Content-Length", "0"))
            limit = 65536 if self.path in ("/api/ask","/api/device/remove") else 4096
            if not 0 < length <= limit:
                raise ValueError()
            payload = json.loads(self.rfile.read(length))
            if not isinstance(payload, dict):
                raise ValueError()
            if self.path == "/api/configure":
                self.library.configure(payload)
                self.library.trigger_sync()
            elif self.path == "/api/sync":
                if not self.library.configuration()["paired"]:
                    raise LibraryError("Verbinde zuerst deinen Rekorder in den Einstellungen.")
                self.library.trigger_sync()
            elif self.path in ("/api/device/recordings", "/api/device/remove"):
                self.respond(200, self.library.device_library(payload if self.path.endswith("/remove") else None))
                return
            elif self.path == "/api/device/output":
                self.respond(200, self.library.device_output(payload))
                return
            elif self.path == "/api/tags":
                self.respond(200, {"tags": self.library.set_tags(payload.get("key"), payload.get("tags"))})
                return
            elif self.path == "/api/search":
                self.respond(200, {"keys": self.library.search(payload.get("query"), payload.get("day", ""))})
                return
            elif self.path == "/api/chatgpt-login":
                self.library.start_chatgpt_login()
            elif self.path == "/api/ask":
                self.respond(200, self.library.ask(payload.get("question"), payload.get("history", ())))
                return
            elif self.path in ("/api/transcribe", "/api/summarize"):
                self.library.start_job(payload.get("key"), self.path[5:])
            else:
                self.respond(404, {"error": "Aktion nicht gefunden."})
                return
            self.respond(202, {})
        except LibraryError as error:
            self.respond(409, {"error": str(error)})
        except ProviderError as error:
            self.respond(502, {"error": str(error)})
        except (ValueError, UnicodeError):
            self.respond(400, {"error": "Die Eingabe ist ungültig."})
        except (OSError, HTTPException):
            self.respond(502, {"error": "Die Anfrage konnte nicht abgeschlossen werden."})


def main():
    parser = argparse.ArgumentParser(description=__doc__)
    parser.add_argument("--port", default=8766, type=int)
    parser.add_argument("--open", action="store_true", help="open the library in the default browser")
    parser.add_argument("--directory", type=Path, default=Path(__file__).resolve().parents[1] / "data/library")
    args = parser.parse_args()
    os.umask(0o077)
    # Claim the port before starting any jobs, including when a second app launches.
    server = ThreadingHTTPServer(("127.0.0.1", args.port), lambda *a, **k: Handler(*a, library=library, **k))
    library = Library(args.directory)
    Thread(target=library.supervise, daemon=True).start()
    Thread(target=library.process_automatically, daemon=True).start()
    library.processing_wake.set()
    Thread(target=library.export_automatically, daemon=True).start()
    library.obsidian_wake.set()
    address = f"http://localhost:{server.server_address[1]}/"
    print(f"Mimo-Pocket-Bibliothek: {address}", flush=True)
    if args.open:
        Thread(target=webbrowser.open, args=(address,), daemon=True).start()
    if os.getenv("MIMO_DESKTOP") == "1":
        def monitor_parent():
            sys.stdin.buffer.read()
            server.shutdown()
        Thread(target=monitor_parent, daemon=True).start()
    server.serve_forever()


if __name__ == "__main__":
    main()
