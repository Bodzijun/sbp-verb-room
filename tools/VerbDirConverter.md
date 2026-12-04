# VerbDir converter

## Quick start (Windows)

1. Open the **`tools`** folder of the Windows download and double-click **`VerbDir Converter.cmd`**. The folder must contain `verbdir_tool.exe` next to the script; if the window says `verbdir_tool.exe was not found`, you started a copy of the script without the rest of the folder.
2. **`.csv`** files convert immediately. **`.sofa`** files need Python 3 with the `numpy` and `h5py` packages (a free one-time install): press **Set up SOFA support** once. The window tells you what is missing: install Python from python.org (tick *Add python.exe to PATH*), restart the converter, press **Set up SOFA support** again, and it installs the packages for you.
3. Pick the file (or a folder of files), check the profile name, press **Convert**, then load the resulting `.verbdir` in Verb Room: source **Instrument** → **Load .verbdir file…**.

## Quick start (macOS / Linux)

1. Extract the full VST3 download and open a terminal in the extracted folder. Keep the files in `tools/` together. From that folder run:

   ```sh
   cd tools
   ./verbdir-converter.sh my.csv
   ```

2. To try the included synthetic example, run `./verbdir-converter.sh examples/example_directivity.csv --order 1 --license CC0-1.0`. The script chooses the ID and name from the filename, saves the profile beside the input, and validates the result. Use `-o` to choose a different output path and `--help` to see the available options. CSV and WAV directory conversion work without Python.
3. For HDF5 SOFA, run `./verbdir-converter.sh --setup-sofa`. It checks for Python 3, `numpy` and `h5py` and asks before installing packages for the current user. The macOS system `python3` may prompt to install Xcode Command Line Tools. You can also use Python from python.org or install it with `brew install python`. On distributions and Homebrew versions that enforce PEP 668, the setup command explains how to use a virtual environment and select its Python with `VERBDIR_PYTHON`.
4. If Gatekeeper blocks the converter, check that you trust the downloaded archive. The wrapper removes the quarantine attribute from its selected `verbdir_tool` on macOS and sets its executable bit. If the wrapper itself has lost its executable permission, run `sh ./verbdir-converter.sh` with your input path.
5. In Verb Room, select the source and choose **Instrument → Load .verbdir file…**.

The macOS and Linux builds are checked through CI. The project owner has no Mac for hands-on testing.

For CSV input details and a prompt you can give to an agent with terminal access, see [AI-assisted directivity conversion](../docs/Directivity_AI_assisted_en.md).

## Converter details

`verbdir_tool --help` lists the unchanged CSV, SOFA, WAV-directory and validation options used by `tools/VerbDirConverter.ps1`.

### If "Set up SOFA support" fails (h5py cannot be built)
If the log shows `Failed building wheel for h5py` or `Unable to load dependency HDF5`, your Python is probably too new: prebuilt `h5py` packages for the newest Python version are often not published yet, so pip tries to compile it. Install **Python 3.13 or 3.12** (python.org; it can sit next to the newer one), close the converter, start it again and press **Set up SOFA support**. On Windows the converter now prefers 3.13 / 3.12 / 3.11 / 3.10 through the `py` launcher; on macOS and Linux select one with `export VERBDIR_PYTHON=python3.13`.

SOFA extraction supports **HDF5 SOFA only**, via Python 3 with `numpy` and `h5py` (`python -m pip install numpy h5py`). There is no native NetCDF3 Classic reader. The earlier E13 progress log's native-NetCDF3 statement was incorrect. Re-export Classic files as HDF5 SOFA before conversion.

The assumed source-relative frame is +x forward, +y left, +z up. SourceView/SourceUp and world-position offsets are not transformed. Use data already expressed in that frame. `--clockwise-azimuth` flips handedness for both spherical and Cartesian positions. Multi-file averages match coordinates within 1e-6 unit-vector distance; incompatible or ambiguous/duplicate grids are rejected rather than averaged by row.

Python is launched directly without a shell. `VERBDIR_PYTHON` can select an executable path (not a command with additional arguments); otherwise Windows uses `python`, POSIX uses `python3`. Missing Python or packages produces an actionable error. Filenames containing shell metacharacters remain literal.

`.verbdir` validation reads at most 65,537 bytes and rejects anything above 64 KiB. WAV input is limited to 64 MiB per file, checks actual chunk/frame lengths before allocation, and rejects truncation. Output remains `VERBDIR 1`, seven bands, SH order 0..8; profile loading rejects unusable positive radiation and verifies post-clipping unit power.
