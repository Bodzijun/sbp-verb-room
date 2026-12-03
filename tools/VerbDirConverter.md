# VerbDir converter

## Quick start (Windows)

1. Open the **`tools`** folder of the Windows download and double-click **`VerbDir Converter.cmd`**. The folder must contain `verbdir_tool.exe` next to the script; if the window says `verbdir_tool.exe was not found`, you started a copy of the script without the rest of the folder.
2. **`.csv`** files convert immediately. **`.sofa`** files need Python 3 with the `numpy` and `h5py` packages (a free one-time install): press **Set up SOFA support** once. The window tells you what is missing: install Python from python.org (tick *Add python.exe to PATH*), restart the converter, press **Set up SOFA support** again, and it installs the packages for you.
3. Pick the file (or a folder of files), check the profile name, press **Convert**, then load the resulting `.verbdir` in Verb Room: source **Instrument** → **Load .verbdir file…**.

`verbdir_tool --help` lists the unchanged CSV, SOFA, WAV-directory and validation options used by `tools/VerbDirConverter.ps1`.

SOFA extraction supports **HDF5 SOFA only**, via Python 3 with `numpy` and `h5py` (`python -m pip install numpy h5py`). There is no native NetCDF3 Classic reader. The earlier E13 progress log's native-NetCDF3 statement was incorrect. Re-export Classic files as HDF5 SOFA before conversion.

The assumed source-relative frame is +x forward, +y left, +z up. SourceView/SourceUp and world-position offsets are not transformed. Use data already expressed in that frame. `--clockwise-azimuth` flips handedness for both spherical and Cartesian positions. Multi-file averages match coordinates within 1e-6 unit-vector distance; incompatible or ambiguous/duplicate grids are rejected rather than averaged by row.

Python is launched directly without a shell. `VERBDIR_PYTHON` can select an executable path (not a command with additional arguments); otherwise Windows uses `python`, POSIX uses `python3`. Missing Python or packages produces an actionable error. Filenames containing shell metacharacters remain literal.

`.verbdir` validation reads at most 65,537 bytes and rejects anything above 64 KiB. WAV input is limited to 64 MiB per file, checks actual chunk/frame lengths before allocation, and rejects truncation. Output remains `VERBDIR 1`, seven bands, SH order 0..8; profile loading rejects unusable positive radiation and verifies post-clipping unit power.
