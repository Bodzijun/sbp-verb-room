# AI-assisted directivity conversion

## Convert with an agent

Give your input file or WAV directory to an AI agent with local terminal or code execution access, such as Claude Code, Codex, Cursor, or ChatGPT with Code Interpreter if its environment can access and run the matching package. The agent runs `verbdir_tool` or `verbdir-converter.sh`, checks the output with `--validate`, and returns the resulting file. Conversion fits real spherical harmonics to directional measurements by weighted least squares with Tikhonov regularization. A chat-only AI cannot reliably perform the fit or run the validator.

## What a .verbdir contains

- The first non-blank, non-comment line is `VERBDIR 1`. Full lines starting with `#` after trimming whitespace are comments. The file limit is 65,536 bytes.
- The required `id` is one token of 1–64 ASCII letters, digits, underscores, hyphens or dots. The ID `none` is reserved. The required `name` is 1–128 bytes after trimming.
- Optional metadata are `category` (1–64 bytes), `license` (1–128 bytes), `attribution` (up to 512 bytes), and `model` (`0` or `1`, where `1` marks an analytic model). Text values occupy the rest of the line and leading and trailing whitespace is trimmed.
- `order N` specifies the maximum spherical harmonic degree, from 0 to 8, and must precede the `band` rows. Order 0 has one direction-independent coefficient per band. Order `N` has `(N+1)^2` real SH coefficients in ACN order.
- `bands 125 250 500 1000 2000 4000 8000` lists the seven octave-band center frequencies in Hz. Each appears once in a `band <Hz> <coefficients>` row. The converter writes frequencies and the parser also accepts indices 0–6. Every coefficient must be finite with absolute value at most 1,000,000.
- On load, Verb Room normalizes each band's directional gain to unit mean-square power over the sphere after gain clipping. The validator uses the same parser and rejects profiles that cannot be normalized or lack usable positive radiation.

## Prepare the input

- **CSV.** Supply one direction per row in the order `azimuth_deg,elevation_deg,125,250,500,1000,2000,4000,8000`. The converter reads columns by position. Commas, semicolons, and whitespace are accepted as separators. Put an optional header on the first physical line. Band values are finite linear amplitudes by default. Use `--db` for amplitude dB, converted as `10^(dB/20)`.
- **Directions.** Use the source-relative frame with +x forward, +y left and +z up. Azimuth 0° is forward, positive azimuth is toward the left, and positive elevation is up. Use `--clockwise-azimuth` when the input azimuth increases clockwise. For order `N`, provide at least `(N+1)^2` samples and distribute them over the sphere.
- **SOFA and WAV.** SOFA must be HDF5 and requires Python 3 with `numpy` and `h5py`. Use source-relative positions already in the expected frame. The converter does not apply SOFA SourceView or SourceUp transforms. For a WAV directory, include `elevation` and `azimuth` followed by angles in each filename, as in `Calibrated_IR_elevation_-10_azimuth_125.wav`. See the [converter guide](../tools/VerbDirConverter.md) for setup and platform instructions.

## Try the included CSV

Run these commands in PowerShell from the root of the extracted Windows package. The six synthetic directions support order 1 and the example is licensed CC0-1.0.

```powershell
.\tools\verbdir_tool.exe --csv .\tools\examples\example_directivity.csv -o .\example_directivity.verbdir --id example_directivity --name "Example Directivity" --order 1 --license CC0-1.0
.\tools\verbdir_tool.exe --validate .\example_directivity.verbdir
(Get-Item .\example_directivity.verbdir).Length
```

## Prompt to paste into your agent

> Convert the input I give you into a validated Verb Room `.verbdir` file. Find my extracted Verb Room package and its complete `tools/` folder. Identify whether the input is CSV, HDF5 SOFA, or a directory of directional WAV impulse responses. Use the matching input mode in `verbdir_tool` or the platform's `verbdir-converter.sh` wrapper and choose an SH order supported by the sampling. For SOFA, check Python 3, numpy and h5py. Ask for my explicit consent before setting up the Python environment or installing packages. Preserve the source files and write to a new output path. Do not fabricate measurements or SH coefficients. Set license and attribution only from the source documentation, and do not publish third-party data without the required license. After conversion, run the converter's `--validate` mode on the output and count its bytes. If conversion or validation fails, report the exact error and inspect the input format and fit settings. Ask me for corrected data if needed. Deliver a profile only after validation succeeds. Return the file and report its byte count, ID, name and SH order, then tell me how to load it under Instrument → Load .verbdir file… in Verb Room.

## If the data belongs to someone else

You are responsible for checking the license of the original measurements and meeting its terms for derived profiles, including attribution and redistribution. [THIRD_PARTY_DIRECTIVITY.md](../THIRD_PARTY_DIRECTIVITY.md) is an example of attribution for measurement data already shipped with Verb Room.
