"""Contact sheet of frame dumps (debugging aid, no dependencies).

python tools/contact.py out.png saves/frame_*.bmp [--cols N] [--scale K]
Each 768-wide frame is shown at 1/K horizontal and 2/K vertical scale
(the dumps are one field: 768 x 240/280)."""
import struct, sys, zlib


def load_bmp(path):
    b = open(path, 'rb').read()
    off = struct.unpack('<I', b[10:14])[0]
    w, h = struct.unpack('<ii', b[18:26])
    return w, abs(h), b[off:]


def main():
    args = sys.argv[1:]
    cols, scale = 5, 2
    if '--cols' in args:
        i = args.index('--cols'); cols = int(args[i + 1]); del args[i:i + 2]
    if '--scale' in args:
        i = args.index('--scale'); scale = int(args[i + 1]); del args[i:i + 2]
    out, files = args[0], args[1:]
    frames = [load_bmp(f) for f in files]
    w, h = frames[0][0], frames[0][1]
    tw, th = w // scale, h * 2 // scale
    rows = (len(frames) + cols - 1) // cols
    W, H = cols * (tw + 4), rows * (th + 4)
    img = bytearray(W * H * 3)
    for k, (fw, fh, px) in enumerate(frames):
        ox, oy = (k % cols) * (tw + 4), (k // cols) * (th + 4)
        for y in range(th):
            sy = y * scale // 2
            line = px[sy * fw * 4:(sy + 1) * fw * 4]
            o = ((oy + y) * W + ox) * 3
            for x in range(tw):
                sx = x * scale * 4
                img[o:o + 3] = bytes((line[sx + 2], line[sx + 1], line[sx]))
                o += 3
    raw = b''.join(b'\x00' + bytes(img[y * W * 3:(y + 1) * W * 3]) for y in range(H))

    def chunk(t, d):
        c = struct.pack('>I', len(d)) + t + d
        return c + struct.pack('>I', zlib.crc32(t + d) & 0xffffffff)
    png = b'\x89PNG\r\n\x1a\n' + chunk(b'IHDR', struct.pack('>IIBBBBB', W, H, 8, 2, 0, 0, 0))
    png += chunk(b'IDAT', zlib.compress(raw, 6)) + chunk(b'IEND', b'')
    open(out, 'wb').write(png)


if __name__ == '__main__':
    main()
