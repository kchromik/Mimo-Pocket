"""Export library notes into a local Obsidian folder."""
from collections import Counter
from datetime import datetime
from hashlib import sha256
from math import log, sqrt
import os
from pathlib import Path
import re
import tempfile
from urllib.parse import quote


class ExportConflict(Exception):
    pass


def filename(clip):
    if clip.get("legacyName"):
        return clip["legacyName"]
    return f"Mimo Pocket {clip['key'].replace('/', ' - ')}.md"


def title(clip):
    epoch = int(clip["id"][:10])
    if not epoch:
        return f"Memo {clip['id'][-4:]}"
    return "Memo vom " + datetime.fromtimestamp(epoch).strftime("%d.%m.%Y um %H:%M")


def digest(text):
    return sha256(text.encode("utf-8")).hexdigest()


def markdown_tag(tag):
    slug = re.sub(r"[^\w-]+", "-", tag.casefold(), flags=re.UNICODE).strip("-")
    return f"#mimo-pocket/{slug}" if slug else ""


def plain_markdown(text):
    return re.sub(r'([\\`*_{}\[\]<>#+\-!|])', r'\\\1', text)


GENERIC_WORDS = set((
    "abhängig allerdings alles andere aufnahme beispiel bereits bisschen dabei dafür danach darum davon "
    "davor deinem deshalb diese diesem diesen dieser dieses einfach eigentlich einem einen einer eines "
    "etwas fertig fragen gerade gesagt gestern hallo heute hinter immer irgendwas könnte lassen machen "
    "meine meiner möchten müssen nachher nochmal nochmal ohne okay sagen schon seite selber später "
    "steht sowas sowie stand testen tests testaufnahme trotzdem unser unserer waren weitere wurde wurden "
    "wirklich wieder zusammen zusammenfassung"
).split())


def topic_links(clips):
    words = {
        clip["key"]: set(re.findall(r"[^\W\d_]{5,}", (clip.get("transcript") or "").casefold())) - GENERIC_WORDS
        for clip in clips
    }
    frequencies = Counter(word for terms in words.values() for word in terms)
    weights = {word: (1 + log((len(clips) + 1) / (count + 1))) ** 2 for word, count in frequencies.items()}
    norms = {key: sum(weights[word] for word in terms) for key, terms in words.items()}
    similar = {key: [] for key in words}
    for index, a in enumerate(clips):
        left = a["key"]
        for b in clips[index + 1:]:
            right = b["key"]
            shared = words[left] & words[right]
            if len(shared) < 4:
                continue
            score = sum(weights[word] for word in shared) / sqrt(norms[left] * norms[right])
            if score >= 0.33:
                similar[left].append((score, b))
                similar[right].append((score, a))
    return {key: [clip for _, clip in sorted(matches, key=lambda pair: -pair[0])]
            for key, matches in similar.items()}


def memo_body(clip, related, similar=()):
    seconds = clip["ms"] // 1000
    lines = [f"# {title(clip)}", "", f"Aufnahmedauer {seconds // 60:d}:{seconds % 60:02d}", ""]
    tags = list(dict.fromkeys(filter(None, map(markdown_tag, clip["tags"]))))
    lines += [" ".join(["#mimo-pocket", *tags]), "", "## Zusammenfassung", ""]
    no_speech = clip["transcribed"] and not clip.get("transcript")
    summary = clip.get("summary") or ""
    if not summary:
        lines = lines[:-2]
    # Keep formatting while preventing model output from adding Obsidian embeds or raw HTML.
    if summary:
        lines += [summary.replace("!", r"\!").replace("<", "&lt;").replace(">", "&gt;"), ""]
    lines += ["## Transkript", ""]
    transcript = clip.get("transcript") or ("Keine Sprache erkannt." if no_speech else "Das Transkript steht noch aus.")
    if clip.get("uncertain"):
        lines += ["Spracherkennung unsicher. Bitte mit der Aufnahme abgleichen.", ""]
    lines += [plain_markdown(transcript), ""]
    if related:
        lines += ["## Verknüpfte Memos", ""]
        lines += [f"- [{title(other)}](./{quote(filename(other))})" for other in related]
        lines.append("")
    if similar:
        lines += ["## Inhaltlich ähnliche Memos", ""]
        lines += [f"- [{title(other)}](./{quote(filename(other))})" for other in similar]
        lines.append("")
    return "\n".join(lines) + "\n"


def write_note(folder, clip, body):
    path = folder / filename(clip)
    if path.is_symlink():
        raise ExportConflict()
    key = clip["key"]
    tag = f"mimo-pocket-studio:{key}"
    if clip.get("legacyName"):
        tag = f"mimo-studio:{key}"
    region = f"<!-- {tag} {digest(body)} -->\n{body}<!-- /{tag} -->"
    original = None
    if path.exists():
        if not path.is_file():
            raise ExportConflict()
        original = path.read_bytes()
        try:
            text = original.decode("utf-8")
        except UnicodeError as error:
            raise ExportConflict() from error
        pattern = re.compile(fr"<!-- {re.escape(tag)} ([0-9a-f]{{64}}) -->\r?\n(.*?)<!-- /{re.escape(tag)} -->", re.S)
        matches = list(pattern.finditer(text))
        if len(matches) != 1:
            raise ExportConflict()
        found = matches[0]
        if digest(found[2].replace("\r\n", "\n")) != found[1]:
            raise ExportConflict()
        if found[2].replace("\r\n", "\n") == body:
            return False
        if "\r\n" in found[0]:
            region = region.replace("\n", "\r\n")
        updated = (text[:found.start()] + region + text[found.end():]).encode("utf-8")
    else:
        updated = (region + "\n").encode("utf-8")

    temporary = None
    try:
        with tempfile.NamedTemporaryFile(dir=folder, prefix=".mimo-pocket-export-", delete=False) as target:
            temporary = Path(target.name)
            target.write(updated)
        if original is None:
            try:
                os.link(temporary, path)
            except FileExistsError as error:
                raise ExportConflict() from error
        else:
            if path.is_symlink() or path.read_bytes() != original:
                raise ExportConflict()
            temporary.replace(path)
    finally:
        if temporary:
            temporary.unlink(missing_ok=True)
    return True


def export_notes(library, folder):
    clips = []
    errors = 0
    indexed = library.records()
    for clip in indexed:
        try:
            item = library.detail(clip["key"])
            old_name = "Mimo " + item["key"].replace("/", " - ") + ".md"
            if (folder/old_name).exists() and not (folder/filename(item)).exists():
                item["legacyName"] = old_name
            clips.append(item)
        except (OSError, ValueError, OverflowError, EOFError):
            errors += 1
    contextual = topic_links(clips)
    by_tag = {}
    for clip in clips:
        for tag in clip["tags"]:
            by_tag.setdefault(tag.casefold(), []).append(clip)
    saved = conflicts = 0
    for clip in clips:
        try:
            if clip.get("legacyName") and clip["transcribed"]:
                # Preserve completed legacy notes byte for byte, including user annotations.
                legacy = folder/filename(clip)
                if legacy.is_symlink() or not legacy.is_file():
                    raise ExportConflict()
                text = legacy.read_text(encoding="utf-8")
                if "<!-- mimo-studio:" + clip["key"] + " " not in text:
                    raise ExportConflict()
                if "Das Transkript steht noch aus." not in text:
                    saved += 1
                    continue
            related = {}
            for tag in clip["tags"]:
                for other in by_tag[tag.casefold()]:
                    if other["key"] != clip["key"]:
                        related[other["key"]] = other
            links = sorted(related.values(), key=lambda item: item["id"], reverse=True)
            similar = [other for other in contextual[clip["key"]] if other["key"] not in related][:3]
            write_note(folder, clip, memo_body(clip, links, similar))
            saved += 1
        except ExportConflict:
            conflicts += 1
        except (OSError, ValueError, OverflowError, EOFError):
            errors += 1
    return {"saved": saved, "conflicts": conflicts, "errors": errors, "total": len(indexed)}
