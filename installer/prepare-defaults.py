"""Prepare factory defaults from explicitly selected release inputs on Windows."""
import argparse
import hashlib
import json
from pathlib import Path
import re
import shutil
import subprocess
import winreg
import zipfile

PRIVATE = re.compile(
    r"(?i)[a-z]:[/\\]+users[/\\]|-----BEGIN [^-]*PRIVATE KEY-----|"
    r"(?:AKIA|ASIA)[A-Z0-9]{16}|gh[pousr]_[A-Za-z0-9]{36}|"
    r"[\w.+-]+@[\w.-]+\.[a-z]{2,}|https?://|(?<!\w)@[\w.]{2,}"
)
PROFILE_KEY = r"SOFTWARE\XANTARES\ControlProfiles\com.axlebolt.standoff2"


def write_json(path, data):
    path.write_text(json.dumps(data, ensure_ascii=False, separators=(",", ":")) + "\n", encoding="utf-8")


def read_config(path):
    value = json.loads(path.read_text(encoding="utf-8-sig"))
    if PRIVATE.search(json.dumps(value, ensure_ascii=False)):
        raise ValueError(f"Potential private data in {path.name}")
    return value


def copy_tree(source, target, extensions):
    for file in sorted(source.rglob("*")):
        if file.is_symlink() or file.is_junction():
            raise ValueError(f"Unexpected link in {source.name}: {file.name}")
        if not file.is_file() or file.suffix.lower() not in extensions or not file.stat().st_size:
            continue
        output = target / file.relative_to(source)
        output.parent.mkdir(parents=True, exist_ok=True)
        shutil.copyfile(file, output)


def prepare(args, stage):
    with winreg.OpenKey(winreg.HKEY_CURRENT_USER, PROFILE_KEY) as key:
        blob, kind = winreg.QueryValueEx(key, "JsonUtf8")
    if kind != winreg.REG_BINARY:
        raise ValueError("Expected the native UTF-8 control profile")
    profile = json.loads(blob)
    if set(profile) != {"BuiltinVersion", "AutoResolution", "ControlSchemes", "Strings"}:
        raise ValueError("Unexpected control profile schema")
    if PRIVATE.search(json.dumps(profile, ensure_ascii=False)):
        raise ValueError("Potential private data in the control profile")
    matches = [scheme for scheme in profile["ControlSchemes"] if scheme.get("Name") == "1440 × 1080"]
    if len(matches) != 1:
        raise ValueError("Expected exactly one 1440 × 1080 control scheme")
    matches[0]["Name"] = "1280х1024"
    write_json(stage / "standoff-controls.json", profile)

    copy_tree(args.backgrounds, stage / "backgrounds", {".png", ".jpg", ".webp"})
    for name in ("settings.png", "quick-menu.jpg", "16x9/Cathedral_1920x1080.png", "5x4/Cathedral_1920x1536.png"):
        if not (stage / "backgrounds" / name).is_file():
            raise ValueError(f"Missing factory background {name}")

    copy_tree(args.client / "reshade-shaders", stage / "reshade-shaders",
              {".fx", ".fxh", ".png", ".jpg", ".dds", ".cube", ".txt", ""})
    # Ship the active, reviewed game grade and its original preset, without UI history and hotkeys.
    preset = args.client / "Apology-Presets" / "Sandstone-Storm-Grade.ini"
    for source, name in [(preset, "ReShadePreset.ini"),
                         (args.client / "ReShadePreset.ini", "ReShade-Alternate.ini")]:
        content = source.read_text(encoding="utf-8-sig")
        if re.search(r"(?i)[a-z]:[/\\]|(?:^|[=,])\\\\|-----BEGIN", content):
            raise ValueError(f"Absolute path or private material in {source.name}")
        (stage / name).write_text(content, encoding="utf-8")
    (stage / "ReShade.ini").write_text(
        "[GENERAL]\n"
        r"EffectSearchPaths=.\ApologyDefaults\reshade-shaders\Shaders\**" "\n"
        r"TextureSearchPaths=.\ApologyDefaults\reshade-shaders\Textures\**" "\n"
        r"PresetPath=.\ReShadePreset.ini" "\n"
        "SkipLoadingDisabledEffects=1\n",
        encoding="utf-8",
    )

    copy_tree(args.client / "hardware-monitor", stage / "hardware-monitor", {".dll", ".exe", ".json", ".txt"})
    performance = stage / "performance"
    performance.mkdir()
    shutil.copyfile(args.client / "performance" / "PresentMon.exe", performance / "PresentMon.exe")
    shutil.copyfile(args.presentmon_license, performance / "LICENSE.txt")
    shutil.copyfile(args.sensors_license, stage / "hardware-monitor" / "LibreHardwareMonitor-LICENSE.txt")
    pawnio_digest = "1f519a22e47187f70a1379a48ca604981c4fcf694f4e65b734aaa74a9fba3032"
    if hashlib.sha256(args.pawnio.read_bytes()).hexdigest() != pawnio_digest:
        raise ValueError("Unexpected PawnIO 2.2.0 installer")
    shutil.copyfile(args.pawnio, stage / "hardware-monitor" / "PawnIO_setup.exe")

    spammer = stage / "Spammer"
    spammer.mkdir()
    config = read_config(args.spammer / "config.json")
    if set(config) - {"quit_hotkey", "only_when_window_contains", "input_method", "hotkey_mode",
                      "key_hold_ms", "keys", "delays_ms", "spam", "profiles"}:
        raise ValueError("Unexpected Spammer configuration fields")
    if args.spammer_options:
        options = read_config(args.spammer_options)
        for name in config.keys() - {"profiles"}:
            if name in options:
                config[name] = options[name]
        for entry in config["profiles"]:
            profile_options = options.get("profiles", {}).get(entry["phrases_file"], {})
            for key in ("once", "reset", "extra_key", "order", "repeat"):
                if key in profile_options:
                    entry["spam" if key == "repeat" else key] = profile_options[key]
    write_json(spammer / "config.json", config)
    for entry in config["profiles"]:
        name = entry["phrases_file"]
        if not re.fullmatch(r"phrases(?:_[a-zA-Z0-9]+)?\.json", name):
            raise ValueError("Unexpected Spammer phrase filename")
        phrases = read_config(args.spammer / name)
        if not isinstance(phrases, list) or not all(isinstance(item, str) for item in phrases):
            raise ValueError("Unexpected Spammer phrase data format")
        write_json(spammer / name, phrases)
    shutil.copyfile(args.spammer / "toolza.exe", spammer / "toolza.exe")

    (stage / "android").mkdir()
    prepare_training(args.training, args.aapt, stage / "android")
    shutil.copyfile(args.training_notices, stage / "android" / "THIRD-PARTY-NOTICES.txt")


def prepare_training(apk, aapt, directory):
    badging = subprocess.check_output([str(aapt), "dump", "badging", str(apk)], encoding="utf-8", errors="replace")
    package = re.search(r"(?m)^package: name='com\.apology\.training' versionCode='([1-9][0-9]{0,9})'", badging)
    if not package:
        raise ValueError("Expected com.apology.training with a positive versionCode")
    shutil.copyfile(apk, directory / "ApologyTraining.apk")
    (directory / "training-version.txt").write_text(package[1] + "\n", encoding="ascii")


def archive(stage, output):
    inventory = {}
    with zipfile.ZipFile(output / "ApologyDefaults.zip", "x", zipfile.ZIP_DEFLATED) as bundle:
        for path in sorted(stage.rglob("*")):
            if not path.is_file():
                continue
            name = path.relative_to(stage).as_posix()
            if not re.fullmatch(r"[a-zA-Z0-9_./ ()+!@,\[\]&-]{1,180}", name):
                raise ValueError(f"Unsupported default resource name: {name}")
            data = path.read_bytes()
            if not data:
                raise ValueError(f"Empty default resource: {name}")
            inventory[name] = hashlib.sha256(data).hexdigest()
            bundle.writestr(zipfile.ZipInfo(name, (2024, 1, 1, 0, 0, 0)), data, compress_type=zipfile.ZIP_DEFLATED)
    write_json(output / "ApologyDefaults.inventory.json", inventory)
    print(f"Prepared {len(inventory)} factory files")


def main():
    parser = argparse.ArgumentParser(description=__doc__)
    for argument in ("client", "backgrounds", "spammer", "training", "presentmon-license",
                     "sensors-license", "training-notices", "pawnio", "output", "aapt"):
        parser.add_argument(f"--{argument}", required=True, type=Path)
    parser.add_argument("--spammer-options", type=Path)
    args = parser.parse_args()
    args.output.mkdir()
    stage = args.output / "files"
    stage.mkdir()
    prepare(args, stage)
    archive(stage, args.output)


if __name__ == "__main__":
    main()
