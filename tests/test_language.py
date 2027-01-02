"""Check player-facing literals, including diagnostics also used by the engine's logs."""
from pathlib import Path
import re

root = Path(__file__).resolve().parents[1]
table = (root / "play/english.h").read_text(encoding="utf-8")
literal = r'"((?:[^"\\]|\\.)*)"'
pairs = re.findall(r'\{(L?)' + literal + r',\s*L?' + literal + r'\}', table)
labels = {ja for wide, ja, _ in pairs if wide}
errors = {ja for wide, ja, _ in pairs if not wide}
missing = []

for wide, ja, en in pairs:
    def slots(text):
        return sorted(re.findall(r'\{\d\}', text))

    if slots(ja) != slots(en) or ("{s}" in en and "{0}" not in ja):
        missing.append(f"placeholders: {ja} / {en}")
    if ja != "言語 / Language" and re.search("[ぁ-龯]", en):
        missing.append(f"English: {en}")

files = [
    "play/main.cpp", "play/input.h", "play/keys.h", "play/level_ex.h", "play/settings.h", "play/gfx.h",
    "play/arena_play.h", "play/netplay.h", "play/session.h", "play/view.h", "play/realgame_input_win.h",
    "play/realgame_capture_win.h", "play/realgame_keys_win.h", "play/realgame_pad_win.h", "play/realgame_win.h",
    "play/lv50.h", "play/lv50_engine.h", "play/lv50_engine.cpp", "play/lv50_seat.cpp", "play/lv50_seat.h",
    "lv50/real/net_seat.h", "lv50/net/lnet.h", "lv50/net/net_agent.h", "lv50/net/pool_eval.h",
    "lv50/net/search_impl.h", "lv50/net/way_table.h",
]
for name in files:
    source = (root / name).read_text(encoding="utf-8")
    if name == "play/lv50_engine.cpp":
        source = source.split("// ---- 窓を出さない確かめ")[0]
    if name == "play/lv50_seat.cpp":
        source = source.split("struct Failing final")[0]
    for number, line in enumerate(source.splitlines(), 1):
        code = line.partition("//")[0]
        for wide, ja in re.findall(r'(L?)' + literal, code):
            if not re.search("[ぁ-龯]", ja):
                continue
            if wide:
                if ja in labels or ja in ("日本語", "自動 (Auto)"):
                    continue
            else:
                if ja in errors or not (name.startswith(("lv50/", "play/lv50")) or "lv50Missing[" in code):
                    continue
                if any(mark in code for mark in ("report(", "pair(", "mark_ =", "<<", "\\n")):
                    continue
            missing.append(f"{name}:{number}: {ja}")

gui = (root / "gui/english.h").read_text(encoding="utf-8")
captions = re.findall(r'\{L' + literal + r',\s*L' + literal + r'\}', gui)
translations = dict(captions)
if len(translations) != len(captions):
    missing.append("Duplicate GUI caption")
for ja, en in captions:
    if ja not in ("言語 / Language", "自動 (Auto)", "日本語") and re.search("[ぁ-龯]", en):
        missing.append(f"GUI English: {en}")
    if ja.count(r"\0") != en.count(r"\0"):
        missing.append(f"GUI filter: {ja}")

for name in ("gui/generator_gui.cpp", "gui/gui_model.h", "gui/gui_editor.h", "gui/gui_urls.h"):
    source = (root / name).read_text(encoding="utf-8")
    if name.endswith(".cpp"):
        source = re.sub(r"struct PaintProbe .*?(?=LRESULT CALLBACK boardProc)", "", source, flags=re.S)
    for number, line in enumerate(source.splitlines(), 1):
        for ja in re.findall(literal, line.partition("//")[0]):
            if re.search("[ぁ-龯]", ja) and ja not in translations:
                missing.append(f"{name}:{number}: {ja}")

if missing:
    raise SystemExit("\n".join(missing))
print(f"Checked {len(labels)} labels and {len(errors)} diagnostics and {len(captions)} GUI captions")
