# assets

Put the user-supplied files here, untracked:

    assets/Super Mario Kart (USA).zip
    assets/dsp1.bin

The ZIP holds one `.sfc`, the U.S. v1 release without a copier header (MD5
`7f25ce5a283d902694c52fb1152fa61a`); the translator accepts no other image.
For a loose `.sfc`, `make ROM_ZIP=<path> smkx` takes it in place of the ZIP.

`dsp1.bin` is your own dump of the cartridge's DSP-1 (uPD77C25), 8,192 bytes
(MD5 `4865ac61cd758b0f9383fe3d4d3b8694`). With it the build runs the chip's
own program; without it, the geometric model in `falcon/smkx_dsp1.s`.

Nothing in this folder except this file is committed.
