#!/usr/bin/env python3
"""
Offline converter helper: extracts octave-band directional gains (125..8000 Hz)
from SOFA (HDF5 / AES69) files or multi-file SOFA directories into a CSV table
compatible with `verbdir_tool --csv`.

Supported SOFA conventions:
  - GeneralTF (e.g. TH Koeln voice directivity datasets: Data.Real + i*Data.Imag, N = freq Hz)
  - FreeFieldDirectivityTF (Data.Real + i*Data.Imag, N = freq Hz)
  - SimpleFreeFieldHRIR / GeneralFIR / FreeFieldDirectivityFIR (Data.IR time-domain impulse responses, Data.SamplingRate)

No GPL or NC code/data is used.
"""
import argparse
import glob
import math
import os
import sys
try:
    import numpy as np
    import h5py
except ImportError as exc:
    print("SOFA conversion requires Python packages numpy and h5py. Install with: python -m pip install numpy h5py. " + str(exc), file=sys.stderr)
    sys.exit(3)

BAND_CENTERS = [125.0, 250.0, 500.0, 1000.0, 2000.0, 4000.0, 8000.0]


def decode_attr(val):
    if isinstance(val, (bytes, np.bytes_)):
        return val.decode("utf-8", errors="ignore").strip("\x00 ")
    if isinstance(val, np.ndarray):
        if val.dtype.kind in ("S", "U", "O"):
            return " ".join(decode_attr(x) for x in val.flatten()).strip()
    return str(val)


def get_attr(h5obj, name, default=""):
    if name in h5obj.attrs:
        return decode_attr(h5obj.attrs[name])
    return default


def spherical_to_cartesian_deg(az_deg, el_deg, clockwise_az=False):
    az = math.radians(-az_deg if clockwise_az else az_deg)
    el = math.radians(el_deg)
    ce = math.cos(el)
    return (ce * math.cos(az), ce * math.sin(az), math.sin(el))


def extract_directions_deg(f, clockwise_az=False):
    """
    Determine emission directions (az_deg, el_deg) in the source's local frame
    (+x forward, +y left, +z up) from SOFA ReceiverPosition / SourcePosition / ListenerPosition.
    """
    for pos_name in ["ReceiverPosition", "ListenerPosition", "SourcePosition"]:
        if pos_name not in f:
            continue
        ds = f[pos_name]
        arr = np.array(ds, dtype=np.float64)
        arr = np.squeeze(arr)
        if arr.ndim != 2 or arr.shape[0] < 4:
            continue
        pos_type = get_attr(ds, "Type", "spherical").lower()
        units = get_attr(ds, "Units", "").lower()
        # Some SOFA exporters (e.g. Matlab SOFA Toolbox) set Type='cartesian' even when storing (az_deg, el_deg, r_m)
        max_abs_xy = float(np.max(np.abs(arr[:, :2])))
        looks_spherical = ("spherical" in pos_type) or ("degree" in units) or (max_abs_xy > 10.0)
        coords = []
        for row in arr:
            if not looks_spherical:
                x, y, z = float(row[0]), float(row[1]), float(row[2])
                r = math.sqrt(x * x + y * y + z * z)
                if r < 1e-12:
                    az, el = 0.0, 0.0
                else:
                    el = math.degrees(math.asin(max(-1.0, min(1.0, z / r))))
                    az = math.degrees(math.atan2(y, x))
            else:
                az = float(row[0])
                el = float(row[1])
            if clockwise_az:
                az = -az
            coords.append((az, el))
        return coords
    raise ValueError("Could not find a valid multi-point position array in SOFA file.")


def compute_band_energies_from_tf(tf_matrix, freqs_hz):
    """
    tf_matrix: complex array of shape (n_dirs, n_freqs)
    freqs_hz: 1D array of shape (n_freqs,)
    Returns array of shape (n_dirs, 7) with octave-band energy sum(|H|^2 * df) or mean(|H|^2).
    """
    n_dirs = tf_matrix.shape[0]
    freqs = np.asarray(freqs_hz, dtype=np.float64).flatten()
    mag_sq = np.abs(tf_matrix) ** 2
    out = np.zeros((n_dirs, len(BAND_CENTERS)), dtype=np.float64)
    sqrt2 = math.sqrt(2.0)

    for b, fc in enumerate(BAND_CENTERS):
        flo = fc / sqrt2
        fhi = fc * sqrt2
        mask = (freqs >= flo) & (freqs <= fhi)
        if np.any(mask):
            out[:, b] = np.mean(mag_sq[:, mask], axis=1)
        else:
            idx = int(np.argmin(np.abs(freqs - fc)))
            out[:, b] = mag_sq[:, idx]
    return out


def compute_band_energies_from_ir(ir_matrix, fs):
    """
    ir_matrix: real array of shape (n_dirs, n_samples)
    fs: sample rate in Hz
    """
    n_dirs, n_samp = ir_matrix.shape
    n_fft = max(4096, 1 << (n_samp - 1).bit_length())
    spec = np.fft.rfft(ir_matrix, n=n_fft, axis=1)
    freqs = np.fft.rfftfreq(n_fft, d=1.0 / float(fs))
    return compute_band_energies_from_tf(spec, freqs)


def process_single_sofa(path, condition_index=None, clockwise_az=False, min_reliable_hz=0.0):
    if not h5py.is_hdf5(path):
        raise ValueError("SOFA input must be HDF5; NetCDF3 Classic is not supported. Re-export as HDF5 SOFA.")
    with h5py.File(path, "r") as f:
        lic = get_attr(f, "License", get_attr(f, "APIName", ""))
        conv = get_attr(f, "SOFAConventions", "")
        coords = extract_directions_deg(f, clockwise_az=clockwise_az)
        n_dirs = len(coords)

        if "Data.Real" in f and "Data.Imag" in f:
            real = np.array(f["Data.Real"], dtype=np.float64)
            imag = np.array(f["Data.Imag"], dtype=np.float64)
            tf = real + 1j * imag
            freqs = None
            for fn in ["N", "Data.N", "f"]:
                if fn in f:
                    freqs = np.array(f[fn], dtype=np.float64).flatten()
                    break
            if freqs is None:
                raise ValueError(f"Missing frequency axis 'N' in {path}")

            # Handle shapes: (M, R, N) where either M=n_dirs or R=n_dirs
            if tf.ndim == 3:
                if tf.shape[1] == n_dirs and tf.shape[2] == len(freqs):
                    # Shape (M_conditions, R_dirs, N_freqs) - e.g. TH Koeln voice datasets
                    if condition_index is not None:
                        tf_list = [tf[condition_index, :, :]]
                    else:
                        tf_list = [tf[m, :, :] for m in range(tf.shape[0])]
                elif tf.shape[0] == n_dirs and tf.shape[2] == len(freqs):
                    # Shape (M_dirs, R_receivers, N_freqs)
                    if condition_index is not None:
                        tf_list = [tf[:, condition_index, :]]
                    else:
                        tf_list = [tf[:, r, :] for r in range(tf.shape[1])]
                else:
                    raise ValueError(f"Unexpected Data.Real shape {tf.shape} for n_dirs={n_dirs}, n_freqs={len(freqs)}")
            elif tf.ndim == 2:
                tf_list = [tf]
            else:
                raise ValueError(f"Unsupported Data.Real ndim={tf.ndim}")

            pwr_accum = np.zeros((n_dirs, len(BAND_CENTERS)), dtype=np.float64)
            for t in tf_list:
                pwr = compute_band_energies_from_tf(t, freqs)
                # Normalize each condition/phoneme by its mean spherical power per band before averaging
                band_means = np.maximum(1e-18, np.mean(pwr, axis=0, keepdims=True))
                pwr_accum += pwr / band_means
            pwr_avg = pwr_accum / float(len(tf_list))

        elif "Data.IR" in f:
            ir = np.array(f["Data.IR"], dtype=np.float64)
            fs = 48000.0
            if "Data.SamplingRate" in f:
                fs = float(np.array(f["Data.SamplingRate"]).flatten()[0])
            if ir.ndim == 3:
                if ir.shape[0] == n_dirs:
                    ir_2d = ir[:, 0 if condition_index is None else condition_index, :]
                elif ir.shape[1] == n_dirs:
                    ir_2d = ir[0 if condition_index is None else condition_index, :, :]
                else:
                    raise ValueError(f"Unexpected Data.IR shape {ir.shape} for n_dirs={n_dirs}")
            elif ir.ndim == 2:
                ir_2d = ir
            else:
                raise ValueError(f"Unsupported Data.IR ndim={ir.ndim}")
            pwr_avg = compute_band_energies_from_ir(ir_2d, fs)
        else:
            raise ValueError(f"SOFA file {path} has neither Data.Real/Imag nor Data.IR")

        if min_reliable_hz > 125.0:
            # Blend 125 Hz band toward 50% omnidirectional + 50% 250 Hz pattern when chamber cutoff > 125 Hz
            m250 = np.maximum(1e-18, np.mean(pwr_avg[:, 1]))
            p250_norm = pwr_avg[:, 1] / m250
            pwr_avg[:, 0] = 0.5 + 0.5 * p250_norm

        gains = np.sqrt(np.maximum(1e-12, pwr_avg))
        return coords, gains, conv, lic


def main():
    ap = argparse.ArgumentParser(description="Extract octave-band directional gains from SOFA to CSV.")
    ap.add_argument("input", help="Input .sofa file or directory/glob of .sofa files")
    ap.add_argument("-o", "--output", required=True, help="Output CSV path")
    ap.add_argument("--condition", type=int, default=None, help="Optional 0-based condition/phoneme index")
    ap.add_argument("--clockwise-azimuth", action="store_true", help="Negate azimuth (convert CW to CCW)")
    ap.add_argument("--min-reliable-hz", type=float, default=0.0, help="Low-frequency chamber cutoff in Hz")
    args = ap.parse_args()

    if os.path.isdir(args.input):
        files = sorted(glob.glob(os.path.join(args.input, "*.sofa")))
    elif os.path.isfile(args.input):
        # Prefer a literal filename, even if it contains glob metacharacters.
        files = [args.input]
    elif "*" in args.input or "?" in args.input:
        files = sorted(glob.glob(args.input))
    else:
        files = [args.input]

    if not files:
        print(f"Error: no SOFA files found for '{args.input}'", file=sys.stderr)
        sys.exit(1)

    ref_coords = None
    pwr_sum = None
    for fp in files:
        coords, gains, conv, lic = process_single_sofa(
            fp,
            condition_index=args.condition,
            clockwise_az=args.clockwise_azimuth,
            min_reliable_hz=args.min_reliable_hz,
        )
        pwr = gains ** 2
        band_means = np.maximum(1e-18, np.mean(pwr, axis=0, keepdims=True))
        pwr_norm = pwr / band_means
        if ref_coords is None:
            ref_coords = coords
            pwr_sum = pwr_norm
        else:
            if len(coords) != len(ref_coords):
                raise ValueError(f"Grid mismatch across SOFA files: {len(coords)} vs {len(ref_coords)}")
            # Match actual unit directions, including equivalent azimuths/poles.
            def xyz(coords):
                return np.array([spherical_to_cartesian_deg(a,e) for a,e in coords])
            reference=xyz(ref_coords); incoming=xyz(coords)
            order=[]; used=set()
            for direction in reference:
                distances=np.linalg.norm(incoming-direction,axis=1)
                matches=np.flatnonzero(distances < 1e-6)
                if len(matches)!=1 or int(matches[0]) in used:
                    raise ValueError("Grid mismatch or duplicate directions across SOFA files")
                index=int(matches[0]); used.add(index); order.append(index)
            pwr_sum += pwr_norm[order]

    pwr_mean = pwr_sum / float(len(files))
    gains_final = np.sqrt(np.maximum(1e-12, pwr_mean))

    with open(args.output, "w", encoding="utf-8") as out:
        out.write("# azimuth_deg,elevation_deg,b125,b250,b500,b1000,b2000,b4000,b8000\n")
        for (az, el), g in zip(ref_coords, gains_final):
            vals = ",".join(f"{v:.6f}" for v in g)
            out.write(f"{az:.4f},{el:.4f},{vals}\n")


if __name__ == "__main__":
    try:
        main()
    except (ValueError, OSError, IndexError, KeyError) as exc:
        print("SOFA conversion failed: " + str(exc), file=sys.stderr)
        sys.exit(1)
