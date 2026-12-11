from argparse import ArgumentParser
import hashlib
import json
from pathlib import Path
import re

VERSION = re.compile(r"(?:0|[1-9][0-9]{0,2})(?:\.(?:0|[1-9][0-9]{0,2})){2}")
TARGET = "qubit-esp32s3-16mb-v1"
MIN_OTA_VERSION = (1, 0, 2)
MAX_HISTORY = 16


def version_key(value: str) -> tuple[int, ...]:
    if not isinstance(value, str) or not VERSION.fullmatch(value):
        raise ValueError("Use MAJOR.MINOR.PATCH with values 0–999")
    return tuple(map(int, value.split(".")))


def previous_releases(path: Path, latest: tuple[int, ...]) -> list[dict]:
    if not path.exists():
        return []
    previous = json.loads(path.read_text(encoding="utf-8"))
    if not isinstance(previous, dict) or previous.get("schema") != 1 or previous.get("target") != TARGET:
        raise ValueError("The previous catalog is incompatible")
    history = previous.get("history", [])
    if not isinstance(history, list):
        raise ValueError("The previous catalog contains an invalid history")
    releases = {}
    for item in [previous, *history]:
        if not isinstance(item, dict):
            raise ValueError("Invalid history record")
        version = item.get("version")
        key = version_key(version)
        if key < MIN_OTA_VERSION or key >= latest:
            continue
        size, digest = item.get("size"), item.get("sha256")
        if type(size) is not int or not 32768 <= size <= 0x300000:
            raise ValueError(f"Invalid OTA size for {version}")
        if not isinstance(digest, str) or not re.fullmatch(r"[a-f0-9]{64}", digest):
            raise ValueError(f"Invalid OTA digest for {version}")
        fields = {"version": version, "size": size, "sha256": digest}
        if key in releases and releases[key] != fields:
            raise ValueError(f"Conflicting release records for {version}")
        releases[key] = fields
    return [releases[key] for key in sorted(releases, reverse=True)[:MAX_HISTORY]]


def descriptor_string(binary: bytes, offset: int) -> str:
    return binary[offset:offset + 32].split(b"\0", 1)[0].decode("ascii")


def main():
    parser = ArgumentParser(description="Generate the Qubit Matrix stable OTA catalog")
    parser.add_argument("version")
    parser.add_argument("image", type=Path)
    parser.add_argument("--apps", type=Path, default=Path("channel/apps.json"))
    parser.add_argument("--output", type=Path, default=Path("channel/stable.json"))
    parser.add_argument("--previous", type=Path, default=Path("channel/stable.json"))
    args = parser.parse_args()
    try:
        version = version_key(args.version)
        if version < MIN_OTA_VERSION:
            raise ValueError("The minimum supported OTA release is 1.0.2")
        history = previous_releases(args.previous, version)
    except ValueError as error:
        parser.error(str(error))
    image = args.image.read_bytes()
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
        "target": TARGET,
        "version": args.version,
        "size": len(image),
        "sha256": hashlib.sha256(image).hexdigest(),
        "apps": apps,
        "history": history,
    }
    args.output.write_text(json.dumps(catalog, ensure_ascii=False, indent=2) + "\n", encoding="utf-8", newline="\n")
    print(f"{args.output}  {len(image)} bytes  SHA-256 {catalog['sha256']}")


if __name__ == "__main__":
    main()
