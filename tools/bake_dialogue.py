"""Bake Thai dialogue and story data into PS2 GS text runs."""
import json
import subprocess
from pathlib import Path
from PIL import Image, ImageDraw, ImageFont, features

if not features.check_feature("raqm"):
    raise RuntimeError("Pillow must support libraqm for Thai shaping")
font_path = subprocess.check_output(
    ["fc-match", "-f", "%{file}", "Garuda:lang=th"], text=True
).strip()
font = ImageFont.truetype(font_path, 14, layout_engine=ImageFont.Layout.RAQM)

dialogue = json.loads(Path("data/dialogue.json").read_text(encoding="utf-8"))
missions = json.loads(Path("data/missions.json").read_text(encoding="utf-8"))
story = json.loads(Path("data/story.json").read_text(encoding="utf-8"))
npcs = json.loads(Path("data/npcs.json").read_text(encoding="utf-8"))["npcs"]
quests = json.loads(Path("data/side_quests.json").read_text(encoding="utf-8"))["quests"]

lines = list(dialogue["lines"])
mission_start = len(lines)
for mission in missions["missions"]:
    lines.extend([mission["name"], mission["hint"]])
ui_start = len(lines)
lines.extend(missions["ui"])

def add_line(value):
    index = len(lines)
    lines.append(value)
    return index

chapter_rows = []
for chapter in story["chapters"]:
    chapter_rows.append((
        chapter["map_id"],
        add_line(chapter["title"]),
        add_line(chapter["clue"]),
        add_line(chapter["ending"]),
    ))

area_map = {
    "หมู่บ้านปลายลม": 1,
    "ท่าเรือเก่า": 2,
    "สวนชาเนินหมอก": 3,
    "ประภาคารปลายแหลม": 4,
    "สถานีรถไฟและลานชุมชน": 5,
}
npc_positions = [
    (-3.0, -2.0), (2.5, -2.0), (3.0, 3.0), (-2.5, -3.0),
    (-3.0, 4.0), (3.5, 1.5), (-2.0, 0.0), (2.0, 3.0),
]
npc_rows = []
for i, npc in enumerate(npcs):
    npc_rows.append((
        area_map[npc["home_area"]],
        npc_positions[i][0], npc_positions[i][1],
        add_line(npc["name"]), add_line(npc["role"]),
        add_line(npc["dialogue"]["first"]),
        add_line(npc["dialogue"]["after_clue"]),
        add_line(npc["dialogue"]["after_sidequest"]),
        i,
        *npc["schedule"]["home"],
        *npc["schedule"]["morning"],
        *npc["schedule"]["afternoon"],
        *npc["schedule"]["evening"],
    ))

quest_rows = []
for quest in quests:
    npc_index = next(i for i, npc in enumerate(npcs) if npc["id"] == quest["npc_id"])
    quest_rows.append((
        npc_index, quest["chapter_unlock"],
        {"collect": 0, "photo": 1, "deliver": 2}[quest["type"]],
        quest["target_count"],
        add_line(quest["title"]), add_line(quest["objective"]),
        add_line(quest["completion_line"]),
        len(quest_rows),
        add_line(quest["reward"]["item_name"]),
    ))

if len(missions["missions"]) != 3 or len(chapter_rows) != 5 or len(npc_rows) != 8 or len(quest_rows) != 8:
    raise ValueError("Unexpected story data counts")
for i, mission in enumerate(missions["missions"]):
    if mission["map"] != i + 1 or mission["type"] != i or mission["target"] != (3 if i == 0 else 1):
        raise ValueError("Unsupported legacy mission layout")

runs = []
offsets = [0]
for line in lines:
    box = font.getbbox(line, language="th")
    width = max(1, int(box[2] - box[0]) + 2)
    height = max(32, int(box[3] - box[1]) + 2)
    if width > 540 or height > 42:
        raise ValueError("Dialogue line too long for one-line PS2 HUD: " + line)
    image = Image.new("L", (width, height))
    ImageDraw.Draw(image).text(
        (1 - box[0], 1 - box[1]), line, font=font, fill=255, language="th"
    )
    for y in range(height):
        x = 0
        while x < width:
            if image.getpixel((x, y)) < 100:
                x += 1
                continue
            start = x
            while x < width and image.getpixel((x, y)) >= 100:
                x += 1
            runs.append((start, y, x - start))
    offsets.append(len(runs))

out = [
    "/* Generated from UTF-8 JSON by tools/bake_dialogue.py. */",
    "typedef struct { unsigned short x,y,w; } TextRun;",
    "static const TextRun text_runs[] = {",
]
out += ["{%d,%d,%d}," % run for run in runs]
out += [
    "};",
    "static const unsigned int text_offsets[] = {" + ",".join(map(str, offsets)) + "};",
]
for key in ("greetings", "choices", "responses"):
    out.append("static const int dlg_%s[] = {%s};" % (key, ",".join(map(str, dialogue[key]))))
out.append("#define MISSION_TEXT_START %d" % mission_start)
out.append("#define UI_TEXT_START %d" % ui_start)
out.append(
    "static const Mission missions[3] = {%s};" % ",".join(
        "{%d,%d,%d,%d}" % (m["type"], m["map"], m["target"], mission_start + 2 * i)
        for i, m in enumerate(missions["missions"])
    )
)
Path("src/dialogue_text.h").write_text("\n".join(out) + "\n")

ending_rows = []
for choice in story.get("ending_choices", []):
    ending_rows.append((add_line(choice["label"]), add_line(choice["result"])))
if len(ending_rows) != 2:
    raise ValueError("Expected exactly two ending choices")

story_out = [
    "/* Generated story/NPC/quest data. Text IDs index dialogue_text.h. */",
    "#define STORY_TEXT_COUNT %d" % len(lines),
    "typedef struct { int map_id,title,clue,ending; } StoryChapter;",
    "typedef struct { int map_id; float x,z; int name,role,first,after_clue,after_quest,quest_index; float home_x,home_z,morning_x,morning_z,afternoon_x,afternoon_z,evening_x,evening_z; } StoryNpc;",
    "typedef struct { int npc_index,chapter_unlock,type,target,title,objective,completion,reward_item,reward_name; } StoryQuest;",
    "static const StoryChapter story_chapters[5] = {",
]
story_out += ["{%d,%d,%d,%d}," % row for row in chapter_rows]
story_out += ["};", "static const StoryNpc story_npcs[8] = {"]
story_out += ["{%d,%.2ff,%.2ff,%d,%d,%d,%d,%d,%d,%.2ff,%.2ff,%.2ff,%.2ff,%.2ff,%.2ff,%.2ff,%.2ff}," % row for row in npc_rows]
story_out += ["};", "static const StoryQuest side_quests[8] = {"]
story_out += ["{%d,%d,%d,%d,%d,%d,%d,%d,%d}," % row for row in quest_rows]
story_out += ["};", "static const int ending_choice_text[2] = {%d,%d};" % tuple(row[0] for row in ending_rows), "static const int ending_result_text[2] = {%d,%d};" % tuple(row[1] for row in ending_rows)]
Path("src/story_data.h").write_text("\n".join(story_out) + "\n")
