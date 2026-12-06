"""Stage two local MPC OS 3.10.1 VST2 folders and zip each folder."""

import json
from pathlib import Path
import shutil
import struct
import xml.etree.ElementTree as ET


ROOT = Path(__file__).resolve().parents[1]
VST = ROOT / "vst"
cfg = json.loads((VST / "vst.json").read_text())
folder = f"{cfg['vendor']} - VST - {cfg['name']}"
uid = int.from_bytes(cfg["uid"].encode(), "big")
version = "1.0.0"
assert cfg["version"] == 1000

for arch, file_key, machine, elf_class, list_name in (
    ("armv7", "file32", 40, 1, "pluginList-arm.xml"),
    ("aarch64", "file64", 183, 2, "pluginList-arm-64bit.xml"),
):
    binary = ROOT / "build" / arch / "plugin" / cfg["so"]
    with binary.open("rb") as stream:
        elf = stream.read(20)
    if elf[:4] != b"\x7fELF" or elf[4] != elf_class or struct.unpack_from("<H", elf, 18)[0] != machine:
        raise SystemExit(f"{binary} has the wrong ELF architecture")
    destination = ROOT / "build" / "candidate" / arch
    staged = destination / folder
    shutil.copytree(VST / "build" / "skin" / folder, staged, dirs_exist_ok=True)
    shutil.copy2(binary, staged / cfg["so"])
    shutil.copy2(ROOT / "LICENSE", staged / "LICENSE")
    if (ROOT / "NOTICE").is_file():
        shutil.copy2(ROOT / "NOTICE", staged / "NOTICE")
    licenses = staged / "licenses"
    licenses.mkdir(exist_ok=True)
    shutil.copy2(ROOT / "third_party/nlohmann/LICENSE.MIT", licenses / "nlohmann.txt")
    shutil.copy2(ROOT / "vst/OPEN-MPC-LICENSE.txt", licenses / "open-mpc.txt")
    version_tree = ET.parse(staged / "version.xml")
    version_tree.find("version").text = version + ".0"
    ui_version = version_tree.find("uiversion")
    if ui_version is None:
        ui_version = ET.SubElement(version_tree.getroot(), "uiversion")
    ui_version.text = "0.1.0.0"
    version_tree.write(staged / "version.xml", encoding="utf-8", xml_declaration=True)
    meta = {"name": cfg["name"], "manufacturer": cfg["vendor"], "uid": f"0x{uid:08x}",
            "kind": "effect", "category": "Effect", "numInputs": 2, "numOutputs": 2,
            "version": version, file_key: cfg["so"]}
    (staged / "plugin.json").write_text(json.dumps(meta, indent=2) + "\n")
    (staged / "Groover").mkdir(exist_ok=True)
    (staged / "Groover" / "README.txt").write_text("Copy extracted groove JSON files here, then reopen the plugin.\n")
    shutil.copy2(VST / "build" / "pluginlist-entry.xml", destination / list_name)
    (ROOT / "dist").mkdir(exist_ok=True)
    output = ROOT / "dist" / f"{cfg['name']}-{version}-candidate-mpc-{arch}"
    zip_path = shutil.make_archive(str(output), "zip", root_dir=destination, base_dir=folder)
    print(zip_path)
