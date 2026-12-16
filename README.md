# edl2d00

Compiles an EdLib `.EDL` editor file into a v4 `.D00` player file.

The EDL is the editor's working set — three 0xFF00-byte segments of fixed-size
slots with plenty of slack. The D00 is the compiled delivery format —
byte-packed, deduplicated and pointer-indirected. This tool builds the D00 from
the segments alone; **no reference D00 is needed**.

The folder is self-contained: it carries its own copy of the PKWARE DCL
decompressor, so it has no dependency on anything else in the repository.

## Build

```bash
make
# or
gcc -Wall -Wextra -O2 -std=c99 -o edl2d00 edl2d00.c pkware.c
```

## Usage

```bash
edl2d00 input.edl [output.d00]        # compile
edl2d00 input.edl -t reference.d00    # byte-compare, do not write
edl2d00 input.edl -u [prefix]         # dump raw SEG1/SEG2/SEG3
```

`output.d00` defaults to the input path with the extension replaced. The `-u`
mode replaces the old standalone `edl_unpack` tool; the prefix defaults to the
input filename stem.

## How it works

1. Decompress the EDL with PKWARE DCL (`pkware_explode`) → SEG1/SEG2/SEG3.
2. Read the nine order lists from SEG1 (one per voice, 0x1C70-byte slots) and
   the sequences they reference from SEG2 (170 slots of 384 bytes).
3. Build the instrument map: `{0}` plus every instrument named by a `Cxxx`
   event or by byte 0 of a SpFX record, sorted ascending. Instrument 0 is always
   present because it is the channel default.
4. Emit the regions in order, patching the two forward-referencing pointer
   tables (the header table at 0x6B and the SeqPointer table) once their targets
   are known.

## Output layout

```
0x0000  Header             SEG3 bytes 0x00–0x6A verbatim + pointer table
0x0077  Order lists        9 voice order lists, back to back
   ↓    Tpoin block        9 × WORD pointer + 9 × BYTE volume + 5 × 00 + FFFF
   ↓    SpFX table         8-byte records; region omitted if the song has none
   ↓    SeqPointer table   one WORD per sequence
   ↓    Sequence data      run-length coded event words, each run ended by FFFF
   ↓    Instrument table   16 bytes each + one all-zero terminator entry
   ↓    Info block         a single FFFF word
```

The header pointer table at 0x6B holds, in order: Tpoin, SeqPointer, Instrument
table, Info block, SpFX table, `FFFF`. When a song has no SpFX records the SpFX
pointer is set equal to the SeqPointer value.

## The three rules that are easy to get wrong

- **Run counts cap at `1Fh`, not `FFh`.** Bit `0x2000` of a note word is a
  per-note flag sharing the high byte with the repeat count. Longer runs spill
  into extra words.
- **A silent voice compiles to `speed FFFEh`** — four bytes, with no loop word.
  Emitting the usual `FFFF` + loop costs exactly two bytes per silent voice.
- **A SpFX record's instrument is byte 0 only**; byte 1 is a flags byte
  (`00h`/`80h`/`B0h`) that is copied unchanged. Reading the pair as a
  little-endian word renumbers the wrong thing.

## Format reference

[`EDL_format.md`](EDL_format.md) documents both formats in full: the EDL
segment layout and header fields, the D00 regions summarised above, the
sequence run-length coding including the note-off, tie and rest cases, and the
order-list, tpoin, SpFX and instrument-table encodings. It also records which
earlier readings of the format turned out to be wrong, and the one tpoin
padding detail that is still unexplained.

## Notes

EDLIB.EXE's `-c` flag ("Convert EDL to D00") is explicitly marked "NOT READY
YET", and no D00 compiler was found anywhere in the executable — see
[`../analysis/edlib_exe_segments.asm`](../analysis/edlib_exe_segments.asm). The
shipped `.D00` files were compiled by a separate internal tool, so there was no
reference implementation to lift; the rules above were recovered by
byte-diffing.
