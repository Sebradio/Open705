#!/usr/bin/env python3
r"""Cut the SD card's DSP files from an image of the IC-705's DSP/FPGA
flash (IC553, 2 MiB): dsp.image.bin from decoder/ic705_decode.py, or a dump
of the chip itself:

    python tools/dsp_split.py dsp.image.bin OUTDIR

writes OUTDIR/FPGA.BIN (the bitstream, from 0x180008) and OUTDIR/DSPPROG.BIN
(the SHARC program, from 0x040008): each after its 8-byte tag, up to the
next part, with the erased (FF) tail cut off. APP.BIN sends them in place
of the flash's (src/app/dsp_files.c); copy them to \IC-705\:

    python tools/ic705_update.py OUTDIR/FPGA.BIN OUTDIR/DSPPROG.BIN

They are Icom's code: keep them out of the repository."""
import os
import sys

PARTS = [("DSPPROG.BIN", 0x040000, 0x080000), ("FPGA.BIN", 0x180000, 0x200000)]


def main():
    if len(sys.argv) != 3:
        sys.exit(__doc__)
    image = open(sys.argv[1], "rb").read()
    if len(image) != 2 * 1024 * 1024:
        sys.exit("%s: %d bytes, not a 2 MiB flash dump" % (sys.argv[1], len(image)))
    os.makedirs(sys.argv[2], exist_ok=True)
    for name, start, end in PARTS:
        tag = image[start:start + 8].decode("ascii", "replace")
        data = image[start + 8:end].rstrip(b"\xff")
        open(os.path.join(sys.argv[2], name), "wb").write(data)
        print("%-12s tag %s, %d bytes" % (name, tag, len(data)))


if __name__ == "__main__":
    main()
