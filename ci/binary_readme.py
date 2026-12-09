"""Generate the English README shipped inside a Verb Room binary package."""
import argparse
from pathlib import Path


def write_binary_readme(stage: Path, version: str, target: str) -> None:
    instructions = {
        "win64": (
            "Windows x64",
            "Copy the entire `Verb Room.vst3` folder to "
            "`C:\\Program Files\\Common Files\\VST3\\`.\n\n"
            "The Windows build requires an AVX2/FMA-capable CPU. No Visual C++ Redistributable is needed. "
            "WebView2 Runtime is required for the new interface (normally present on Windows 10/11); "
            "without it the classic editor opens.\n\n"
            "To convert directivity profiles, open the extracted `tools/` folder and run `VerbDir Converter.cmd`.",
        ),
        "macos-universal": (
            "macOS Universal (Apple Silicon and Intel)",
            "Copy the entire `Verb Room.vst3` bundle to "
            "`~/Library/Audio/Plug-Ins/VST3/` or `/Library/Audio/Plug-Ins/VST3/`.\n\n"
            "The package is ad-hoc signed, not notarized. If macOS blocks it, right-click the plug-in and choose "
            "Open, or run `xattr -dr com.apple.quarantine \"Verb Room.vst3\"`. The new web interface uses the system "
            "WKWebView; to use the classic interface, press `Classic UI` in the Theme menu or set `VERB_UI=classic`.\n\n"
            "See INSTALL.txt for this build's macOS requirements and signing status.\n\n"
            "To convert directivity profiles, open the extracted `tools/` folder in Terminal and run "
            "`./verbdir-converter.sh` with your input path.",
        ),
        "linux-x86_64": (
            "Linux x86_64",
            "Extract the tar.gz archive to preserve file permissions, then copy the entire "
            "`Verb Room.vst3` directory to `~/.vst3/`.\n\n"
            "See INSTALL.txt for this build's system-library requirements.\n\n"
            "To convert directivity profiles, open the extracted `tools/` folder in a terminal and run "
            "`./verbdir-converter.sh` with your input path.",
        ),
    }
    platform_name, installation = instructions[target]
    guides = [
        ("Release notes", f"docs/Release_{version}_en.md"),
        ("User manual", "docs/Manual_en.md"),
        ("Energy analyzer", "docs/Energy_analyzer_0.1.14_en.md"),
        ("Positioned dry and scene organization", "docs/Spatial_editor_0.1.12_en.md"),
        ("Preset exchange and Keep I/O", "docs/Presets_0.1.10_en.md"),
        ("Cross-platform builds", "docs/Cross_platform_builds_en.md"),
        ("Directivity converter", "tools/VerbDirConverter.md"),
        ("AI-assisted directivity conversion", "docs/Directivity_AI_assisted_en.md"),
    ]
    links = [f"- [{label}]({path})" for label, path in guides if (stage / path).is_file()]
    text = (
        f"# Verb Room {version}\n\n"
        f"VST3 audio effect for **{platform_name}**.\n\n"
        "## Installation\n\n"
        "1. Save your project and close REAPER or your other DAW.\n"
        "2. Install the complete plug-in folder as described below. "
        "Do not copy only the executable inside it.\n"
        "3. Reopen your DAW and rescan VST3 plug-ins if necessary.\n\n"
        f"{installation}\n\n"
        "## Getting started\n\n"
        "Insert Verb Room on an audio track or bus. Select a room and match the host's "
        "track channels, sends and plug-in input pins to the sources configured in Verb Room. "
        "A room preset does not create DAW tracks or sends.\n\n"
        "Instrument libraries, orchestral samples and Vienna instruments are not included.\n"
    )
    if links:
        text += "\n## English guides\n\n" + "\n".join(links) + "\n"
    if (stage / "INSTALL.txt").is_file():
        text += "\nRead INSTALL.txt for package-specific instructions and requirements.\n"
    if any((stage / "docs").glob("*_uk.md")) or any(stage.glob("*_uk.md")):
        text += "\nFiles ending in `_uk.md` are optional Ukrainian versions of the documentation.\n"
    license_name = "LICENSE.txt" if (stage / "LICENSE.txt").is_file() else "LICENSE"
    text += f"\n## License\n\nGNU Affero General Public License v3.0. See {license_name}.\n"
    if (stage / "THIRD_PARTY_DIRECTIVITY.md").is_file():
        text += "\n[THIRD_PARTY_DIRECTIVITY.md](THIRD_PARTY_DIRECTIVITY.md) lists the CC BY third-party directivity data and attribution.\n"
    (stage / "README.md").write_text(text, encoding="utf-8")


if __name__ == "__main__":
    parser = argparse.ArgumentParser(description=__doc__)
    parser.add_argument("stage", type=Path)
    parser.add_argument("--version", required=True)
    parser.add_argument("--platform", choices=("win64", "macos-universal", "linux-x86_64"), required=True)
    args = parser.parse_args()
    if not args.stage.is_dir():
        parser.error("stage must be an existing package directory")
    write_binary_readme(args.stage, args.version, args.platform)
