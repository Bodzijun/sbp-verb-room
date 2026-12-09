# Binary package documentation

The primary README and installation instructions inside downloadable VST3 archives are English. Optional Ukrainian guides keep the `_uk.md` suffix; English guides use `_en.md`.

`ci/package_vst3.py` generates the English README through `ci/binary_readme.py`, writes platform-specific requirements in `INSTALL.txt`, and produces an archive with a `.sha256` companion. It reads the release version from `CMakeLists.txt`, so the 0.6.2 archives are `VerbRoom-0.6.2-win64.zip`, `VerbRoom-0.6.2-macos-universal.zip` and `VerbRoom-0.6.2-linux-x86_64.tar.gz`. The Windows x64 build links the static C runtime (`/MT`), so no Visual C++ Redistributable is required.

All three packages include the directivity converter in `tools/`. Build `verbdir_tool` in the same Release build as the VST3, then package both together.

```powershell
python ci/package_vst3.py --build-dir build-msvc --platform win64 --output-dir dist
```

Windows ships `verbdir_tool.exe`, `VerbDir Converter.cmd` and `VerbDirConverter.ps1`. The macOS Universal and Linux x86_64 packages ship the Ninja Release executable `verbdir_tool` and the terminal wrapper `verbdir-converter.sh`. The macOS converter is ad-hoc signed and checked for both arm64 and x86_64. The macOS zip (`ditto`) and Linux tar.gz preserve executable permissions.

Each archive also includes the VST3 bundle, licenses, `THIRD_PARTY_DIRECTIVITY.md`, presets, `tools/VerbDirConverter.md`, the HDF5 SOFA helper `tools/sofa_to_verbdir.py`, the synthetic CSV in `tools/examples/`, and the AI-assisted conversion guides in `docs/`. The macOS and Linux archives are built by CI.

After changing documentation in an existing archive, verify that all VST3 bundle files still have the same hashes and regenerate the archive's SHA-256 checksum. Changing only documentation does not require replacing an installed plug-in.
