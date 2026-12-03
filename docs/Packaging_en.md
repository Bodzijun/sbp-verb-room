# Binary package documentation

The primary README and installation instructions inside downloadable VST3 archives are English. Optional Ukrainian guides keep the `_uk.md` suffix; English guides use `_en.md`.

`ci/package_vst3.py` generates the English README through `ci/binary_readme.py`, writes platform-specific requirements in `INSTALL.txt`, and produces an archive with a `.sha256` companion. It reads the release version from `CMakeLists.txt`.

The Windows x64 package includes the converter in `tools/`. Build `verbdir_tool` in the same Release build as the VST3, then package both together.

```powershell
python ci/package_vst3.py --build-dir build-msvc --platform win64 --output-dir dist
```

The Windows archive contains `tools/verbdir_tool.exe`, `tools/VerbDir Converter.cmd`, `tools/VerbDirConverter.ps1`, `tools/VerbDirConverter.md` and `tools/sofa_to_verbdir.py`. It also ships the complete VST3 bundle, licenses and directivity attribution, presets and guides. The macOS and Linux CI archives omit the Windows converter folder.

After changing documentation in an existing archive, verify that all VST3 bundle files still have the same hashes and regenerate the archive's SHA-256 checksum. Changing only documentation does not require replacing an installed plug-in.
