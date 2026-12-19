"""Compares --audio_record recordings (6-channel 32-bit float WAV, 48 kHz):
the same scene played with --native_audio_runtime off (XACT) and on (SBX's
cue runtime). Needs numpy.

  python audio_ab.py compare OFF.wav ON.wav [--start S] [--length S]
      Aligns ON to OFF (cross-correlation of the first seconds with sound),
      then per channel: the level of each and the difference (dB), the
      difference in third-octave bands, and the null (the residual of
      ON - OFF against OFF, in dB; -inf is identical). Also the largest
      level difference over 100 ms windows.

  python audio_ab.py mono OFF.wav REF.wav [--start S] [--length S]
      XACT's routing of a mono cue. OFF: a menu effect (say the cursor's)
      with the runtime off; REF: the same with the runtime on and
      --audio_cue_mono_levels=1,0,0,0,0,0 (front left alone at 1.0, a known
      reference). Turn the music down to 0 in the options for both. Prints
      each channel's level against the reference, as the setting's value.

  python audio_ab.py levels FILE.wav
      Each channel's level over the whole file and per second.
"""

import argparse
import struct
import sys

import numpy as np

CHANNELS = ["FL", "FR", "FC", "LFE", "BL", "BR"]
RATE = 48000


def read_wav(path):
    with open(path, "rb") as f:
        data = f.read()
    if data[:4] != b"RIFF" or data[8:12] != b"WAVE":
        sys.exit(f"{path}: not a WAV file")
    at = 12
    channels = rate = bits = fmt = None
    samples = None
    while at + 8 <= len(data):
        tag, size = data[at:at + 4], struct.unpack("<I", data[at + 4:at + 8])[0]
        body = data[at + 8:at + 8 + size]
        if tag == b"fmt ":
            fmt, channels, rate = struct.unpack("<HHI", body[:8])
            bits = struct.unpack("<H", body[14:16])[0]
        elif tag == b"data":
            # A run that didn't end cleanly may leave a short size: read to the end.
            body = data[at + 8:]
            body = body[: len(body) // (channels * bits // 8) * (channels * bits // 8)]
            if bits == 32:
                samples = np.frombuffer(body, dtype="<f4")
            else:
                samples = np.frombuffer(body, dtype="<i2").astype(np.float32) / 32768.0
            break
        at += 8 + size + (size & 1)
    if samples is None or rate != RATE:
        sys.exit(f"{path}: expected a {RATE} Hz recording")
    return samples.reshape(-1, channels)


def db(x):
    return 20 * np.log10(max(float(x), 1e-12))


def rms(x):
    return float(np.sqrt(np.mean(np.square(x, dtype=np.float64)))) if len(x) else 0.0


def first_sound(x, threshold=1e-4):
    loud = np.nonzero(np.max(np.abs(x), axis=1) > threshold)[0]
    return int(loud[0]) if len(loud) else 0


def align(a, b, seconds=4.0):
    """The offset of b against a (b[i + offset] matches a[i])."""
    ma, mb = a.sum(axis=1), b.sum(axis=1)
    sa, sb = first_sound(a), first_sound(b)
    n = int(seconds * RATE)
    wa, wb = ma[sa:sa + n], mb[sb:sb + n]
    size = 1
    while size < len(wa) + len(wb):
        size *= 2
    corr = np.fft.irfft(np.fft.rfft(wb, size) * np.conj(np.fft.rfft(wa, size)), size)
    lag = int(np.argmax(corr))
    if lag > size // 2:
        lag -= size
    return sb - sa + lag


def window(x, start, length):
    s = int(start * RATE)
    e = len(x) if length is None else s + int(length * RATE)
    return x[s:e]


def bands(x):
    spectrum = np.abs(np.fft.rfft(x * np.hanning(len(x)))) ** 2
    freqs = np.fft.rfftfreq(len(x), 1 / RATE)
    out = []
    centre = 31.5
    while centre < 20000:
        lo, hi = centre / 2 ** (1 / 6), centre * 2 ** (1 / 6)
        sel = (freqs >= lo) & (freqs < hi)
        out.append((centre, float(spectrum[sel].sum())))
        centre *= 2 ** (1 / 3)
    return out


def compare(args):
    a, b = read_wav(args.off), read_wav(args.on)
    offset = align(a, b)
    print(f"ON is offset {offset} samples ({offset / RATE * 1000:.1f} ms) against OFF")
    if offset >= 0:
        b = b[offset:]
    else:
        a = a[-offset:]
    n = min(len(a), len(b))
    a, b = window(a[:n], args.start, args.length), window(b[:n], args.start, args.length)
    print(f"compared: {len(a) / RATE:.2f} s")
    print("channel   OFF dB    ON dB   diff dB   null dB")
    for c, name in enumerate(CHANNELS):
        la, lb, res = rms(a[:, c]), rms(b[:, c]), rms(b[:, c] - a[:, c])
        if la == 0 and lb == 0:
            continue
        print(f"{name:7} {db(la):8.2f} {db(lb):8.2f} {db(lb) - db(la):9.2f} {db(res) - db(la):9.2f}")
    fold_a, fold_b = a.sum(axis=1), b.sum(axis=1)
    print("\nall channels summed, third-octave bands (ON - OFF, dB):")
    for (centre, pa), (_, pb) in zip(bands(fold_a), bands(fold_b)):
        if pa > 1e-9 or pb > 1e-9:
            print(f"  {centre:7.0f} Hz {10 * np.log10(max(pb, 1e-20) / max(pa, 1e-20)):7.2f}")
    step = RATE // 10
    worst = (0.0, 0)
    for i in range(0, len(fold_a) - step, step):
        la, lb = rms(fold_a[i:i + step]), rms(fold_b[i:i + step])
        if la > 1e-3:
            d = abs(db(lb) - db(la))
            if d > worst[0]:
                worst = (d, i)
    print(f"\nlargest 100 ms level difference: {worst[0]:.2f} dB at {worst[1] / RATE:.2f} s")


def mono(args):
    a, b = read_wav(args.off), read_wav(args.ref)
    offset = align(a, b)
    if offset >= 0:
        b = b[offset:]
    else:
        a = a[-offset:]
    n = min(len(a), len(b))
    a, b = window(a[:n], args.start, args.length), window(b[:n], args.start, args.length)
    reference = rms(b[:, 0])
    if reference == 0:
        sys.exit("REF has no sound on front left")
    levels = []
    for c, name in enumerate(CHANNELS):
        level = rms(a[:, c]) / reference
        # The sign: does the channel follow the reference or invert it?
        if level > 1e-4 and np.dot(a[:, c], b[:, 0]) < 0:
            level = -level
        levels.append(level)
        print(f"{name:4} {level:8.4f} ({db(abs(level)):7.2f} dB)")
    print("\n--audio_cue_mono_levels=" + ",".join(f"{l:.4f}".rstrip("0").rstrip(".") or "0" for l in levels))


def levels(args):
    x = read_wav(args.file)
    print(f"{len(x) / RATE:.2f} s")
    print("whole: " + "  ".join(f"{n} {db(rms(x[:, c])):7.2f}" for c, n in enumerate(CHANNELS)))
    for s in range(0, len(x) // RATE):
        part = x[s * RATE:(s + 1) * RATE]
        print(f"{s:5d} s " + "  ".join(f"{n} {db(rms(part[:, c])):7.2f}" for c, n in enumerate(CHANNELS)))


def main():
    p = argparse.ArgumentParser(description=__doc__, formatter_class=argparse.RawDescriptionHelpFormatter)
    sub = p.add_subparsers(dest="command", required=True)
    c = sub.add_parser("compare")
    c.add_argument("off")
    c.add_argument("on")
    m = sub.add_parser("mono")
    m.add_argument("off")
    m.add_argument("ref")
    for q in (c, m):
        q.add_argument("--start", type=float, default=0.0)
        q.add_argument("--length", type=float, default=None)
    lv = sub.add_parser("levels")
    lv.add_argument("file")
    args = p.parse_args()
    {"compare": compare, "mono": mono, "levels": levels}[args.command](args)


if __name__ == "__main__":
    main()
