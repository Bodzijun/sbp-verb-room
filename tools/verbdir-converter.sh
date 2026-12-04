#!/bin/sh
set -u

usage() {
    cat <<'EOF'
Usage:
  verbdir-converter.sh <input.csv | input.sofa | WAV directory> [-o output.verbdir]
      [--id ID] [--name NAME] [--order N] [--category CATEGORY] [--license LICENSE]
      [--attribution TEXT] [--db] [--clockwise-azimuth] [--condition N]
  verbdir-converter.sh --setup-sofa
  verbdir-converter.sh --help

By default, the profile is saved beside the input and named after it.
SOFA input must be HDF5. VERBDIR_PYTHON selects its Python 3 executable.
VERBDIR_TOOL overrides the verbdir_tool executable shipped beside this script.
EOF
}

fail() {
    printf 'Error: %s\n' "$*" >&2
    exit 1
}

python_available() {
    python_path=$(command -v "$VERBDIR_PYTHON") || return 1
    # The macOS system shim can open a GUI installer if no developer tools are selected.
    if [ "$platform" = Darwin ] && [ "$python_path" = /usr/bin/python3 ]; then
        /usr/bin/xcode-select -p >/dev/null 2>&1 || return 1
    fi
    "$VERBDIR_PYTHON" -c 'import sys; sys.exit(sys.version_info.major != 3)' >/dev/null 2>&1
}

sofa_ready() {
    "$VERBDIR_PYTHON" -c 'import numpy, h5py' >/dev/null 2>&1
}

python_hint() {
    printf 'SOFA needs Python 3. Install it or set VERBDIR_PYTHON to a working Python 3 executable.\n' >&2
    if [ "$platform" = Darwin ]; then
        printf '%s\n' 'On macOS the system python3 can prompt to install Xcode Command Line Tools.' \
            'You can use Python from python.org or brew install python instead.' >&2
    fi
}

pip_hint() {
    cat >&2 <<'EOF'
SOFA needs numpy and h5py in the selected Python environment.
If pip tries to build h5py from source and fails (for example "Unable to load dependency HDF5"), your Python is
probably too new: prebuilt h5py packages for the newest Python are often not published yet. Use Python 3.13 or 3.12
(python.org, or "brew install python@3.13") and select it, for example:
  export VERBDIR_PYTHON=python3.13
If pip reports externally-managed-environment (PEP 668 on newer Linux/Homebrew),
you can set up a virtual environment and use it for conversion:
  python3 -m venv .verbdir-venv
  .verbdir-venv/bin/python -m pip install numpy h5py
  export VERBDIR_PYTHON="$PWD/.verbdir-venv/bin/python"
If you explicitly choose to override PEP 668, pip also accepts:
  python3 -m pip install --user --break-system-packages numpy h5py
EOF
}

case ${1-} in
    --help|-h) usage; exit 0 ;;
    '') usage >&2; exit 1 ;;
esac

platform=$(uname -s) || exit 1
export VERBDIR_PYTHON="${VERBDIR_PYTHON:-python3}"
if [ "$1" = --setup-sofa ]; then
    [ "$#" -eq 1 ] || fail '--setup-sofa takes no arguments.'
    python_available || { python_hint; exit 1; }
    if sofa_ready; then
        printf 'SOFA support is ready in %s.\n' "$VERBDIR_PYTHON"
        exit 0
    fi
    printf 'Install numpy and h5py with %s -m pip install --user? [y/N] ' "$VERBDIR_PYTHON" >&2
    read -r answer || exit 1
    answer=${answer%"$(printf '\r')"}
    case $answer in
        y|Y|yes|YES|Yes) ;;
        *) printf 'Installation declined.\n' >&2; exit 1 ;;
    esac
    if "$VERBDIR_PYTHON" -m pip install --user --only-binary=:all: numpy h5py && sofa_ready; then
        printf 'SOFA support is ready in %s.\n' "$VERBDIR_PYTHON"
        exit 0
    fi
    pip_hint
    exit 1
fi

input=$1
shift
while [ "${input%/}" != "$input" ] && [ "$input" != / ]; do
    input=${input%/}
done
if [ -d "$input" ]; then
    input_flag=--wav-dir
    stem=${input##*/}
    case $stem in
        .|..|'')
            input=$(CDPATH= cd -- "$input" && pwd -P) || exit 1
            stem=${input##*/}
            ;;
    esac
else
    [ -f "$input" ] || fail "Input does not exist or is not a regular file: $input"
    case $input in
        *.[cC][sS][vV]) input_flag=--csv ;;
        *.[sS][oO][fF][aA]) input_flag=--sofa ;;
        *) fail 'Expected a CSV file, an HDF5 SOFA file, or a WAV directory.' ;;
    esac
    input_file=${input##*/}
    stem=${input_file%.*}
    stem=${stem:-$input_file}
fi

stem=${stem:-Directivity}
profile_id=$(printf '%s' "$stem" | LC_ALL=C tr -c 'A-Za-z0-9_.-' '_' | cut -b 1-64)
case $profile_id in
    none|.|..|'') profile_id=custom_profile ;;
esac
profile_name=$stem
case $profile_name in
    *[![:space:]]*) ;;
    *) profile_name=Directivity ;;
esac
if [ "$(printf '%s' "$profile_name" | wc -c)" -gt 128 ]; then
    profile_name=$profile_id
fi
case $input in
    */*) output=${input%/*}/$stem.verbdir ;;
    *) output=$stem.verbdir ;;
esac

# Keep metadata and paths as literal arguments and use the final -o for validation.
option=
for argument do
    if [ -n "$option" ]; then
        [ -n "$argument" ] || fail "Empty value for $option."
        case $option in
            -o) output=$argument ;;
            --id)
                case $argument in
                    none|*[!abcdefghijklmnopqrstuvwxyzABCDEFGHIJKLMNOPQRSTUVWXYZ0123456789_.-]*)
                        fail 'Invalid profile ID. Use up to 64 ASCII letters, digits, dots, underscores or hyphens. The ID none is reserved.'
                        ;;
                esac
                [ "${#argument}" -le 64 ] || fail 'Profile ID exceeds 64 bytes.'
                ;;
        esac
        option=
    else
        case $argument in
            -o|--id|--name|--order|--category|--license|--attribution|--condition) option=$argument ;;
            --db|--clockwise-azimuth) ;;
            *) fail "Unknown option: $argument. See --help." ;;
        esac
    fi
done
[ -z "$option" ] || fail "Missing value after $option."

tool=${VERBDIR_TOOL-}
if [ -z "$tool" ]; then
    case $0 in
        /*|[A-Za-z]:/*) script=$0 ;;
        *) script=./$0 ;;
    esac
    tool=${script%/*}/verbdir_tool
    if [ ! -f "$tool" ] && [ -f "$tool.exe" ]; then
        tool=$tool.exe
    fi
else
    case $tool in
        */*|*\\*) ;;
        *) tool=$(command -v "$tool") || fail 'VERBDIR_TOOL was not found. Extract the complete tools/ folder or set VERBDIR_TOOL to the converter executable.' ;;
    esac
fi
case $tool in
    -*) tool=./$tool ;;
esac
[ -f "$tool" ] || fail "Converter executable not found: $tool. Extract the complete tools/ folder from the package."
if [ "$platform" = Darwin ]; then
    xattr -d com.apple.quarantine "$tool" 2>/dev/null || :
    chmod +x "$tool" || fail "Could not make the converter executable: $tool"
fi
[ -x "$tool" ] || fail "Converter is not executable: $tool. Extract the complete tools/ folder with permissions intact."

if [ "$input_flag" = --sofa ]; then
    python_available || { python_hint; exit 1; }
    if ! sofa_ready; then
        printf 'Run verbdir-converter.sh --setup-sofa to check or install dependencies.\n' >&2
        pip_hint
        exit 1
    fi
fi

"$tool" "$input_flag" "$input" -o "$output" --id "$profile_id" --name "$profile_name" "$@" || exit "$?"
"$tool" --validate "$output" || exit "$?"
printf '\nValidated: %s\nVerb Room → source Instrument → Load .verbdir file…\n' "$output"
