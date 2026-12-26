"""Bake UTF-8 dialogue into shaped 1-bit horizontal runs for PS2 GS sprites.
Requires Pillow with libraqm and a Thai font (fonts-thai-tlwg).
"""
import json
import subprocess
from pathlib import Path
from PIL import Image, ImageDraw, ImageFont, features

if not features.check_feature("raqm"):
    raise RuntimeError("Pillow must support libraqm for Thai shaping")
font_path = subprocess.check_output(["fc-match", "-f", "%{file}", "Garuda:lang=th"], text=True).strip()
font = ImageFont.truetype(font_path, 22, layout_engine=ImageFont.Layout.RAQM)
data = json.loads(Path("data/dialogue.json").read_text(encoding="utf-8"))
missions = json.loads(Path("data/missions.json").read_text(encoding="utf-8"))
lines = data["lines"]
mission_start = len(lines)
for m in missions["missions"]:
    lines.extend([m["name"], m["hint"]])
ui_start = len(lines)
lines.extend(missions["ui"])
if len(missions["missions"]) != 3:
    raise ValueError("This prototype expects three missions")
for i,m in enumerate(missions["missions"]):
    if m["map"] != i+1 or m["type"] != i or m["target"] != (3 if i==0 else 1):
        raise ValueError("Unsupported mission layout")
runs = []
offsets = [0]
for line in lines:
    box = font.getbbox(line, language="th")
    width = max(1, int(box[2]-box[0])+2)
    height = max(32, int(box[3]-box[1])+2)
    if width > 540 or height > 42:
        raise ValueError("Dialogue line too long: " + line)
    im = Image.new("L", (width, height))
    ImageDraw.Draw(im).text((1-box[0], 1-box[1]), line, font=font, fill=255, language="th")
    for y in range(height):
        x = 0
        while x < width:
            if im.getpixel((x,y)) < 100:
                x += 1
                continue
            start = x
            while x < width and im.getpixel((x,y)) >= 100:
                x += 1
            runs.append((start,y,x-start))
    offsets.append(len(runs))
out = ["/* Generated from data/dialogue.json. */",
       "typedef struct { unsigned short x,y,w; } TextRun;",
       "static const TextRun text_runs[] = {"]
out += ["{%d,%d,%d}," % r for r in runs]
out += ["};", "static const unsigned int text_offsets[] = {" + ",".join(map(str,offsets)) + "};"]
for key in ("greetings","choices","responses"):
    out.append("static const int dlg_%s[] = {%s};" % (key, ",".join(map(str,data[key]))))
out.append("#define MISSION_TEXT_START %d" % mission_start)
out.append("#define UI_TEXT_START %d" % ui_start)
out.append("static const Mission missions[3] = {%s};" % ",".join("{%d,%d,%d,%d}" % (m["type"],m["map"],m["target"],mission_start+2*i) for i,m in enumerate(missions["missions"])))
Path("src/dialogue_text.h").write_text("\n".join(out)+"\n")
