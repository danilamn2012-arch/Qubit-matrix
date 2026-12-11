from argparse import ArgumentParser
import hashlib
import json
from pathlib import Path
import re


def descriptor_string(binary: bytes, offset: int) -> str:
    return binary[offset:offset + 32].split(b"\0", 1)[0].decode("ascii")


def main():
    parser = ArgumentParser(description="Generate the Qubit Matrix stable OTA catalog")
    parser.add_argument("version")
    parser.add_argument("image", type=Path)
    parser.add_argument("--apps", type=Path, default=Path("channel/apps.json"))
    parser.add_argument("--output", type=Path, default=Path("channel/stable.json"))
    args = parser.parse_args()
    version = r"(?:0|[1-9][0-9]{0,2})(?:\.(?:0|[1-9][0-9]{0,2})){2}"
    image = args.image.read_bytes()
    if not re.fullmatch(version, args.version):
        parser.error("Use MAJOR.MINOR.PATCH with values 0–999")
    if len(image) < 32768 or len(image) > 0x300000 or image[0] != 0xE9:
        parser.error("The image must be an ESP application no larger than the OTA slot")
    if image[0x20:0x24] != bytes.fromhex("3254cdab"):
        parser.error("Application descriptor not found")
    if descriptor_string(image, 0x30) != args.version or descriptor_string(image, 0x50) != "QubitMatrix":
        parser.error("The version or project in the image does not match")
    apps = json.loads(args.apps.read_text(encoding="utf-8"))
    seen = set()
    if not isinstance(apps, list) or len(apps) > 32:
        parser.error("Expected an array with up to 32 app cards")
    for item in apps:
        if not isinstance(item, dict):
            parser.error("Expected app cards with id, name and summary")
        app_id = item.get("id")
        name, summary = item.get("name"), item.get("summary")
        if not isinstance(app_id, str) or not re.fullmatch(r"[a-z][a-z0-9_]{0,14}", app_id) or app_id in seen:
            parser.error("Invalid or duplicate app ID")
        if not isinstance(name, str) or not 1 <= len(name.encode("utf-8")) <= 80:
            parser.error("App names must be 1–80 bytes")
        if not isinstance(summary, str) or len(summary.encode("utf-8")) > 240:
            parser.error("App descriptions can use up to 240 bytes")
        seen.add(app_id)
    catalog = {
        "schema": 1,
        "target": "qubit-esp32s3-16mb-v1",
        "version": args.version,
        "size": len(image),
        "sha256": hashlib.sha256(image).hexdigest(),
        "apps": apps,
    }
    args.output.write_text(json.dumps(catalog, ensure_ascii=False, indent=2) + "\n", encoding="utf-8", newline="\n")
    print(f"{args.output}  {len(image)} bytes  SHA-256 {catalog['sha256']}")


if __name__ == "__main__":
    main()
