# EdLib .EDL File Format

**EdLib v1.05a** by JCH (Jens-Christian Huus) of Vibrants, December 1994.

## Overview

`.EDL` is the native "work" format of the EdLib AdLib (OPL2 FM) music editor. It stores the full editor session state: tracks, sequences, instruments, special effects tables, song metadata, and editor settings. Files are **compressed** and range from ~2 KB to ~9 KB.

The companion `.D00` format is a compiled/packed output for distribution — it is *not* editable back into EDL (intentional one-way conversion).

## Magic Number

Every `.EDL` file begins with the 4-byte signature `00 06 FE FD`. Confirmed across all 27 sample songs in the archive.

The first two bytes (`00 06`) serve double duty: they are both the file magic AND the 2-byte PKWARE DCL header. The remaining two bytes (`FE FD`) are the first 2 bytes of the compressed bitstream.

## Compression — PKWARE Data Compression Library v1.02

EDL files use the **PKWARE Data Compression Library (DCL) v1.02** — the same "implosion" algorithm used by PKZIP 1.x. The DOC states:

> *"Songs with an EDL extension will be compressed to save disk space."*

Both overlay files (`EDLIB.001`, `EDLIB.002`) contain the PKWARE DCL library:

```
PKWARE Data Compression Library(tm)
Copyright 1990-91 PKWARE Inc.  All Rights Reserved.
Patent Pending.
Version 1.02
```

### Physical layout

```
Offset  Size  Description
0000h   1B    PKWARE header byte 0: coded_literals flag (00 = binary mode)
0001h   1B    PKWARE header byte 1: maxdictlength (06 = 4 KB dictionary)
0002h   ?     PKWARE DCL compressed bitstream (LSB-first)
```

The PKWARE 2-byte header is embedded in the file signature. The overlay passes the entire file (starting at offset 0) to the PKWARE library, which reads the 2-byte header before decompressing.

### PKWARE implosion algorithm (for decompression)

The bitstream is read LSB-first from each byte. Each token begins with a 1-bit flag:

| Flag | Meaning |
|------|---------|
| `0`  | Literal byte (next 8 bits = raw byte value, LSB-first) |
| `1`  | Copy reference (length + distance pair) |

**Literal** (binary mode, `coded_literals=0`):
- Read 8 bits, reverse to MSB order → byte value.

**Copy reference**:
1. Decode **length** via Shannon-Fano tree (length codes 2..519; 519 = end-of-stream).
2. Decode **base distance** via Shannon-Fano tree (0..63).
3. Read extra distance bits:
   - If length = 2: 2 extra bits
   - Otherwise: 6 extra bits (maxdictlength for 4 KB dict)
4. `distance = (base_distance << extra_bits) | extra_value`
5. Copy `length` bytes from `output[-distance-1 .. -distance-1+length]`, repeating if source overlaps destination.

**Shannon-Fano tables** are fixed/predefined — see `pkware.c` for the complete
lookup tables for length, distance, and (optionally) coded literals.

### Decompression procedure

```bash
edl2d00 song.edl -u [output_prefix]
```

This produces three 0xFF00-byte segment files:

| File | Contents |
|------|----------|
| `<prefix>.SEG1` | Track data — 9 slots of 0x1C70 bytes |
| `<prefix>.SEG2` | Sequence data — 170 slots of 384 bytes |
| `<prefix>.SEG3` | Song header + instruments + SpFX |

### File structure

The compressed editor state consists of **3 memory segments of 0xFF00 bytes each** (65280 bytes × 3 = ~196 KB max):

| Segment | Address | Contents | Player role |
|---------|---------|----------|-------------|
| 1 | `[0x4C9E]:0x0000` | 9 track slots of 0x1C70 bytes | `CX` = TrackSeg |
| 2 | `[0x4C9C]:0x0000` | 170 sequence slots of 384 bytes | `DX` = SeqSeg |
| 3 | `[0x6A05]:0x0000` | Song header + instruments + SpFX | `BX` = SongSeg |

> **Corrected 2026-07.** Earlier revisions of this document listed SEG2 as the
> instrument table and SEG3 as "SpFX + editor settings". Both were wrong. SEG2
> holds the **sequence** (note) data and the instruments live in **SEG3**.
>
> Verified three ways:
> 1. `EDLIB.EXE:0C4Dh` passes `[0x4C9C]` to the player as `DX` = SeqSeg
>    (see `../analysis/edlib_exe_segments.asm`).
> 2. 170 × 384 = 65,280 = `0xFF00` exactly — SEG2 is an integral number of
>    sequence slots with no room for anything else.
> 3. In `DRX_BUS`, SEG3+`0x94` holds 16-byte instrument records byte-identical
>    to those in `DRX_BUS.D00`.
>
> This mislabelling is why earlier work concluded the note data was "missing"
> from the EDL: it was being searched for in the wrong segment.

These are written verbatim to `temp.edl` by the save routine, then compressed by the PKWARE library into the final `.EDL` file.

### Save pipeline (Shift+F12 / Ctrl+F4)

1. Create `temp.edl`
2. Write 3 uncompressed segments (0xFF00 bytes each) to `temp.edl`
3. Close `temp.edl`
4. DOS EXEC `edlib.001` with output filename as command-line parameter
   - `edlib.001` opens `temp.edl` (input), creates output file, calls PKWARE library
   - PKWARE library compresses using its "implosion" algorithm
5. Delete `temp.edl`

### Load pipeline (F12 / Ctrl+F3)

1. DOS EXEC `edlib.002` with input filename as command-line parameter
   - `edlib.002` opens the input `.EDL` file, creates `temp.edl` (output), calls PKWARE library
   - PKWARE library decompresses the stream
2. Open `temp.edl`
3. Read 3 uncompressed segments (0xFF00 bytes each) into memory
4. Delete `temp.edl`

### Overlay architecture

The actual compression/decompression lives in two separate EXE overlay files:

| File | Size | MD5 | Role |
|------|------|-----|------|
| `EDLIB.EXE` | 47,041 B | `38808F4BD90B1D7B960C5EC0F8DB3874` | Main editor |
| `EDLIB.001` | 7,382 B | `6593A1BDBF540D085F5662EF1C681F60` | Compress: `temp.edl` → `.EDL` |
| `EDLIB.002` | 7,350 B | `6B73DDE0AE3888FCA6E49EB6DB191D3E` | Decompress: `.EDL` → `temp.edl` |

### PKWARE DCL calling convention

The PKWARE library entry points differ between compress and decompress overlays:

| Overlay | Entry | Call |
|---------|-------|------|
| `EDLIB.001` (compress) | `0xC:0x4BE` | `lcall 0xC, 0x4BE` |
| `EDLIB.002` (decompress) | `0xC:0xCFB` | `lcall 0xC, 0xCFB` |

Parameters (same for both):
- **DS:SI** = input buffer (for decompress: entire file starting at offset 0, including 2-byte PKWARE header)
- **CX** = input size
- **ES:DI** = output buffer
- **Dictionary size**: set via variable at `0x9232` = `0x1000` (4 KB)

The library reads a 2-byte header from the start of the input:
- **Byte 0**: literal encoding flag (0 = binary mode, 1 = Shannon-Fano coded literals)
- **Byte 1**: max dictionary length (4, 5, or 6 → dict size = 2<sup>6+n</sup> bytes)

For `.EDL` files the header is `00 06` — binary mode, 4 KB dictionary.

D00 output is *not* produced by this library. The `.D00` is a compiled layout,
not a compressed one — see [D00 Format](#d00-format--compiled-layout) below. No
D00 compiler was found in `EDLIB.EXE`; its `-c` flag is marked "NOT READY YET",
so the shipped `.D00` files were almost certainly built by a separate internal
tool. The rules documented here were recovered by byte-diffing against the
reference corpus rather than lifted from code.

## Segment Layout

Each of the 3 segments is exactly `0xFF00` (65280) bytes. The uncompressed EDL file is 3 × 0xFF00 = 0x2FD00 (195840) bytes.

### Segment 1: Tracks + Sequences (0xFF00 bytes)

**9 fixed track slots**, each pre-allocated at `N × 0x1C70` bytes:

| Track | Slot start | Slot end | Slot size |
|-------|------------|----------|-----------|
| 0 | 0x0000 | 0x1C6F | 0x1C70 |
| 1 | 0x1C70 | 0x38DF | 0x1C70 |
| 2 | 0x38E0 | 0x554F | 0x1C70 |
| 3 | 0x5550 | 0x71BF | 0x1C70 |
| 4 | 0x71C0 | 0x8E2F | 0x1C70 |
| 5 | 0x8E30 | 0xAA9F | 0x1C70 |
| 6 | 0xAAA0 | 0xC70F | 0x1C70 |
| 7 | 0xC710 | 0xE37F | 0x1C70 |
| 8 | 0xE380 | 0xFEFF | 0x1B80 |

Each track slot:

| Offset in slot | Size | Description |
|----------------|------|-------------|
| 0x0000 | 2B | `FFFF` — slot marker |
| 0x0002 | 2B | Speed |
| 0x0004+ | 4B each | Order entries: `transpose`, `sequence#` |
| … | 2B | `FFFF` — end of order list |
| … | 2B | Loop target: index of the entry to jump back to |

The order list is a rigid array of **4-byte pairs**. The editor writes a
transpose word ahead of *every* sequence number, even when it repeats, so the
cursor can read the current transpose without scanning backwards; the D00
compiler keeps only the changes.

The speed word is at `slot + 2`, i.e. at seg1 offsets 0x0002, 0x1C72, 0x38E2,
0x5552, 0x71C2, 0x8E32, 0xAAA2, 0xC712 and 0xE382.

An **unused track** has an empty order list: `FFFF speed FFFF 0000`. It still
carries a speed, and it still compiles into the D00 (as `speed FFFEh`).

**Note on the pointer table at seg3[0x6B..0x76].** These words are *not* seg1
offsets — they are **seg3** offsets. Two of them are live and the compiler reads
them: `seg3[0x6F]` locates the instrument table and `seg3[0x73]` locates the
SpFX table, both within seg3. The rest are editor bookkeeping. In the compiled
`.D00` the whole table is overwritten with offsets into the D00 file itself.
The player never reads the EDL copy — it is given the three segment addresses
directly.

**There is no sequence data in seg1.** The nine track slots tile the whole
segment (8 × 0x1C70 + 0x1B80 = 0xFF00), leaving no room for anything else.
The notes are in seg2.

**Track slot stride.** The value 0x1C70 = 7280 is computed at runtime by
`EDLIB.EXE:2E53h` as `(0xFFFF / voices) - 1` = `(0xFFFF / 9) - 1`. Because
9 × 0x1C70 = 0xFF90 overruns the segment, track 8's slot is truncated to
0x1B80.

### Segment 2: Sequence Data (0xFF00 bytes)

**170 fixed sequence slots** of 384 bytes each — 170 × 384 = 65,280 = `0xFF00`
exactly. Sequence *N* begins at `seg2[N * 384]`.

| Offset in slot | Size | Description |
|----------------|------|-------------|
| 0x0000 | 2B | Row count *N* (default `0x20` = 32) |
| 0x0002 | 4B | Row 0 — WORD event, WORD parameter |
| 0x0006 | 4B | Row 1 |
| … | 4B | 2 words = 4 bytes per row |
| 0x0002 + N×4 | 2B | `FFFFh` end-of-sequence |
| … | | Unused slack out to 384 bytes |

For the default 32 rows the terminator sits at slot+`0x82`. The player resets
`SeqPoi` to 2 (`PLAYER.BIN:01CCh`), so it never sees the row-count word — from
its point of view the slot is simply a word stream ending at `FFFFh`.

The ~250 bytes of slack in every slot are editing headroom: a row can be
inserted without relocating any other sequence. This fixed-slot design is the
main reason the EDL layout differs from `.D00`.

Event words observed:

| Event | Meaning | Parameter |
|-------|---------|-----------|
| `C0xx` | Note on, `xx` = instrument | note number |
| `F000` | Tie / rest | `007E` = sustain, `0000` = rest |
| `90xx` | Set speed | — |

### Segment 3: Song Header + Instruments + SpFX (0xFF00 bytes)

| Offset | Size | Field | Notes |
|--------|------|-------|-------|
| 0x0000 | 6B | Magic | `'JCH'`, `26h`, `02h`, `66h` |
| 0x0006 | 1B | Block type | `00h` = music data |
| 0x0007 | 1B | Player version | `04h` |
| 0x0008 | 1B | Timer speed | Default `46h` (70 Hz) |
| 0x0009 | 1B | Number of tunes | `01h` |
| 0x000A | 1B | Soundcard type | `00h` = AdLib |
| 0x000B | 20h | Song name | 32 bytes, space-padded |
| 0x002B | 20h | Composer name | 32 bytes, space-padded |
| 0x004B | 20h | Reserved | 32 bytes (zeroed) |
| 0x006B | 2B | → Tpoin table | seg3 offset |
| 0x006D | 2B | → SeqPointer table | seg3 offset |
| 0x006F | 2B | → Instrument table | seg3 offset (typically `0094h`) |
| 0x0071 | 2B | → Info block | seg3 offset; in the D00 this points at a lone `FFFFh` |
| 0x0073 | 2B | → SpFX table | seg3 offset |
| 0x0075 | 2B | Endmark | `FFFFh` |
| 0x008B | 9B | Per-channel volume | one byte per voice, copied into the D00 Tpoin block |
| 0x0094+ | ? | Instrument table | 16 bytes per instrument, at the offset from seg3[0x6F] |

The SpFX table is **2048 entries × 8 bytes = 16 KB**, starting at the offset
given by seg3[0x73]. Each record's **byte 0 is an instrument number** and
**byte 1 is a flags byte** (`00h`, `80h` or `B0h` in the corpus) — the pair is
*not* a little-endian word, which matters because the instrument number is
renumbered during compilation but the flags are not.

> The three pointers at 0x6F, 0x71 and 0x73 were previously documented as
> "Special", "FreqTable" and a "segment:offset encoded" SpFX pointer. All three
> readings were wrong; there is no frequency table in the file at all (the
> player generates OPL F-numbers from a built-in table). The values are plain
> seg3 offsets, and 0x6F is the instrument table.

## D00 Format — Compiled Layout

The `.D00` is a **reorganized, byte-packed** version of the 3 EDL segments. The header (0x00–0x6A) is identical to seg3, but the pointer table (0x6B–0x76) is rewritten to point to the compiled data layout.

### D00 header

Bytes 0x00–0x6A are copied from seg3 verbatim. The pointer table at 0x6B–0x76
is rewritten to describe the compiled layout:

| Offset | Points at | Notes |
|--------|-----------|-------|
| 0x006B | Tpoin block | 9 order-list pointers + volumes |
| 0x006D | SeqPointer table | one WORD per sequence |
| 0x006F | Instrument table | 16 bytes per instrument |
| 0x0071 | Info block | a lone `FFFFh` at end of file |
| 0x0073 | SpFX table | equals the SeqPointer value when the song has no SpFX |
| 0x0075 | Endmark | always `FFFFh` |

Nothing else in the header is touched: the magic, version byte, timer speed,
song name and composer all survive unchanged.

### D00 file layout

The regions always appear in this order, each packed immediately after the last
(byte-packed, so most land at odd offsets):

```
Offset  Region             Contents
──────  ─────────────────  ────────────────────────────────────────────────
0x0000  Header             metadata 0x00–0x6A + pointer table 0x6B–0x76
0x0077  Order lists        9 variable-length voice order lists, back to back
   ↓    Tpoin block        9 × WORD pointer + 9 × BYTE volume + 5 × 00 + FFFF
   ↓    SpFX table         8-byte records, omitted entirely if the song has none
   ↓    SeqPointer table   one WORD per sequence, pointing into the next region
   ↓    Sequence data      run-length coded event WORDs, each run ended by FFFF
   ↓    Instrument table   16 bytes each, plus one all-zero terminator entry
   ↓    Info block         a single FFFF word, and end of file
```

Region sizes for the 26-song reference corpus range from 669 bytes
(`PJO_DIP`) to 7028 bytes (`SPACE13`).

#### Order lists (from 0x0077)

One per voice, in voice order. A list is:

```
speed                       ; WORD, from the track slot's second word
[transpose] seq#            ; transpose emitted only when it changes
[transpose] seq#
...
FFFF                        ; end of list
loop                        ; WORD, index of the entry to jump back to
```

A **silent voice** — one whose EDL slot holds no entries at all — is encoded in
four bytes as `speed` followed by `FFFEh`, with **no loop word**. Getting this
wrong costs exactly two bytes per silent voice, which is how the case was found.

#### Tpoin block

Fixed 34 bytes:

```
9 × WORD    offset of each voice's order list
9 × BYTE    per-channel volume, copied from seg3[0x8B..0x93]
5 × BYTE    zero padding
1 × WORD    FFFF
```

The volume bytes are usually all zero, but not always: `ALTTOGA`, `FLASH2`,
`INSTST8`, `JCH_INS8` carry a `10h` on voice 3, `CROONER` an `08h` on voice 6,
and `FILM-ZAK` a `02 08 3F 3F` run on voices 5–8. They must be copied from
seg3[0x8B..0x93] rather than zeroed.

The five padding bytes are zero throughout the 26-song test corpus. A handful
of other D00s in the wild (`BORDELLA`, `FODSVED`, `GURU`, `HISCORE`,
`INTROISM`, `JOZZHUA`, `KNALDOUT`) carry `FF FF 3F 20 00` there instead, which
looks like a tenth order-list stub rather than padding. Those files are not in
the test set and the meaning of the bytes has not been established.

#### SpFX table

The seg3 SpFX table is truncated after its last non-blank record, each record's
byte 0 is renumbered through the instrument map, and byte 1 (flags) is copied
unchanged. Then **trailing zero bytes are trimmed and six zero bytes are
appended**. That trim-then-pad step is why the region is `8N + 4` bytes for some
songs (`MSK_OBER`, `LILETEST`, `SOULSHCK`) and `8N + 6` for others.

Songs with no SpFX records omit the region completely and set the 0x73 pointer
equal to the SeqPointer value.

#### Instrument table

The emitted set is:

> `{0}` ∪ { every instrument named by a `Cxxx` event } ∪ { byte 0 of every SpFX record }

sorted ascending, each entry's 16 bytes copied unchanged from seg3, followed by
one all-zero 16-byte terminator entry. Instrument 0 is always present even when
nothing references it, because it is the channel default. Every `Cxxx` event and
SpFX record is renumbered to the new dense index. For `DRX_BUS`, EDL instruments
0, 3 and 5 become D00 instruments 0, 1 and 2.

### Key differences: EDL segments → D00

| Aspect | EDL | D00 |
|--------|-----|-----|
| Track slots | Fixed 0x1C70-byte slots at N×0x1C70 | Packed contiguously, variable size |
| Track header | `FFFF` marker + SP word at slot+0 | SP word only, no `FFFF` |
| Transpose | `8XYY` word before **every** sequence number | Emitted only when the value changes |
| Sequence data | seg2, 170 fixed slots of 384 B | Packed contiguously behind a pointer table |
| Sequence rows | Fixed 2 words (4 B) per row | Variable-length, run-length coded |
| Sequence index | Implicit: slot address = seq# × 384 | Explicit SeqPointer table |
| Instruments | seg3, at the offset in seg3[0x6F] | Only the *used* ones, compacted in order |
| Alignment | WORD-aligned | BYTE-packed (data at odd offsets) |
| File size | 3×0xFF00 = 195840 B (uncompressed) | Variable (3635 B for DRX_BUS) |

The last four rows are why EDL → D00 is a **compile**, not a repack. Two
transforms in particular discard information:

- **Transpose deduplication.** The editor stores an `8XYY` word ahead of every
  single sequence number so the cursor can read the current transpose without
  scanning backwards. The compiler keeps only the changes.
- **Row-grid collapse.** EDL rows are a rigid 2-word grid; D00 run-length
  codes them, so a note plus three sustain rows becomes one event with a
  repeat count.

### Sequence run-length coding

This is the transform that does the real work, and the one that makes the
conversion irreversible in practice.

EDL stores exactly one 2-word row per tick. The D00 folds a run of identical
ticks into a repeat count carried in the high byte of the note word. A row
counts as a continuation of the previous one when its event is `F000` **and**
its low parameter byte matches what the previous row implies — `7Eh` after a
note (a tie), `00h` after a rest.

For each group of rows:

| Case | Emitted |
|------|---------|
| event `6000` (note off) | one word, `6000h \| count`. The note-off carries its own duration, so no separate note word follows. |
| event `F000` (bare tie/rest) | just the note word |
| any other event | the event word first, then the note word |

The note word is `flag | (count << 8) | note`.

Three details are easy to get wrong, and each was found by byte-diffing against
the corpus:

1. **The count tops out at `1Fh`, not `FFh`.** Bit `0x2000` of the word is a
   per-note flag that shares the high byte with the count. A run longer than 32
   ticks spills into extra words of the form `((k - 1) << 8) | cont`.
2. **The `0x2000` flag only applies to a real note.** When the note byte is
   `00h` (rest) or `7Eh` (tie), the flag must be cleared — otherwise `D006/207E`
   is emitted where the reference has `D006 007E`.
3. **`Cxxx` events are renumbered** through the instrument map before being
   emitted; other event words pass through unchanged.

Each sequence's word stream is terminated by `FFFFh`.

### Sequence (Pattern) event encoding

Each sequence is an array of **single 16-bit WORDs** terminated by `FFFFh`. Playback reads these events one WORD at a time. There is no "WORD 2" — each event occupies exactly 1 WORD.

#### Event type detection

The player checks WORD in this order:

| Condition | Event type |
|-----------|------------|
| `(WORD & 0xF000) == 0xC000` | Set Instrument (`Cxxx`) |
| `(WORD & 0xF000) == 0x9000` | Set Volume (`9xxx`) |
| `(WORD & 0xF000) == 0xB000` | Set SpFX (`Bxxx`) |
| `(WORD & 0xF000) == 0x7000` | Vibrato (`7xxx`) |
| `(WORD & 0xF000) == 0xD000` | Slide Up (`Dxxx`) |
| `(WORD & 0xF000) == 0xE000` | Slide Down (`Exxx`) |
| `(WORD & 0xF000) == 0x6000` | Cut/Stop (`6xxx`) |
| `(WORD & 0xF000) == 0xF000` | Skip (ignored) |
| none of the above | Note event |

For v0 detection: `WORD >> 12 == 0` = note, else effect.
For v1+: effectively `HIBYTE(WORD) < 0x60` classifies as note (since effects start at 0x60+), but the player uses explicit nibble checks.

#### Note event format

Event WORD bit layout:

```
Bit     15 14 13 12 11 10  9  8  7  6  5  4  3  2  1  0
                 T  cnt[4:0]   L [     note[6:0]        ]
```

| Field | Bits | Description |
|-------|------|-------------|
| `cnt` | 12–8 | Duration in frames (0–31). 0 plays for 1 frame minimum. |
| `T` (tie) | 13 | **Tie-note flag** (`0x2000`). If set → tied note (no new key-on). |
| `L` (lock) | 7 | **Locked frequency** flag (`0x80`). If set → transpose is **not** applied. |
| `note` | 6–0 | Note number (7-bit). |

Note values:

| Value | Meaning |
|-------|---------|
| `00h` | **REST** — voice off, silence |
| `01h–7Dh` | Play note (adds channel transpose unless locked) |
| `7Eh` | **HOLD** — continue previous note |
| `7Fh` | (unused) |

#### Effect event format

```
Bits 15-12  Bits 11-0
fx          fxop
```

| fx | Mnemonic | Operation |
|----|----------|-----------|
| 6 | Cut/Stop | Stops voice immediately |
| 7 | Vibrato | `fxop` = vibrato parameter (low byte = speed, high nibble = depth) |
| 8 | Duration | *(v0 only, not in v04.00 player)* |
| 9 | New Level | Sets volume to `fxop & 0x3F` (0 = loudest, 0x3F = silent) |
| 0xB (11) | Set SpFX (v4 only) | `fxop` = SpFX chain index to trigger on next note |
| 0xC (12) | Set Instrument | `fxop` = instrument number (0–4095). Cancels SpFX. |
| 0xD (13) | Slide Up | `fxop` = positive slide increment per tick |
| 0xE (14) | Slide Down | `fxop` = negative slide increment per tick (negated) |
| 0xF (15) | Skip | Ignored, skipped over |

Effects consume **1 WORD** (not 2). The next WORD read is the following event or the `FFFFh` terminator — effects do not require a following note event.

### Instrument table

At `header.instptr`:

**1024 entries × 16 bytes = 16 KB.** Same layout as EDL Segment 2.

```
struct Sinsts {
    unsigned char data[11];   // OPL register data (see below)
    unsigned char tunelev;    // v1-2: LevelPuls index (entry# - 1); v3+: finetune
    unsigned char timer;      // Hard restart timer (frames before next note)
    unsigned char sr;         // Hard restart sustain/release register value
    unsigned char dummy[2];   // Reserved
};
// Total = 16 bytes
```

**OPL register mapping** (rhythm mode disabled, 9-channel FM):

| data[i] | OPL reg | Description |
|---------|---------|-------------|
| [0] | 0x63+op | Modulator: KSL + level |
| [1] | 0x83+op | Modulator: ADSR (attack/decay/sustain/release) |
| [2] | 0x43+op | Carrier: KSL + level |
| [3] | 0x23+op | Modulator: multiple, KSR, ADSR/ADR, vibrato, tremolo |
| [4] | 0xE3+op | Modulator: waveform select |
| [5] | 0x60+op | Carrier: ADSR (attack/decay) |
| [6] | 0x80+op | Carrier: sustain/release |
| [7] | 0x40+op | Carrier: level override (bits 6–7 = KSL, bits 0–5 overwritten by modulator volume) |
| [8] | 0x20+op | Carrier: multiple, KSR, ADSR/ADR, vibrato, tremolo |
| [9] | 0xE0+op | Carrier: waveform select |
| [10] | 0xC0+ch | Feedback (bits 1–3) + Connection (bit 0: 0=FM, 1=additive) |

OPL channel-to-operator mapping: `op = op_table[ch]` where AdLib uses operators 0–8 for channels 0–8.

### SpFX table (version 4 only)

At `header.spfxptr`: **2048 entries × 8 bytes = 16 KB.**

```
struct Sspfx {
    unsigned short instnr;     // Instrument # (0–1023); bit 15 = locked frequencies
    signed char    halfnote;   // Note offset (signed): with locked freq = raw note, else relative
    unsigned char  modlev;     // New modulator level (0xFF = keep current)
    signed char    modlevadd;  // Modulator level change per frame (signed)
    unsigned char  duration;   // Duration in frames (0 = 1 frame)
    unsigned short ptr;        // Linked-list pointer to next entry index (0 = stop)
};
```

### LevelPuls table (versions 1 and 2)

At `header1.lpulptr` (v1) or `header.spfxptr` (v2 — same pointer field, repurposed):

```
struct Slevpuls {
    unsigned char  level;      // New modulator level (0xFF = keep current)
    signed char    voladd;     // Level change per frame (signed)
    unsigned char  duration;   // Duration in frames
    unsigned char  ptr;        // Linked-list pointer to next entry index (0xFF = stop)
};
```

Used as a linked list: each entry points to the next by index. The entry index for a track comes from `inst[tunelev - 1]` if the instrument's `tunelev` field is non-zero and version < 3.

### DataInfo text

At `header.infoptr`: A null-terminated or `FF`-terminated ASCII comment string describing the song. The player trims trailing `FF` and space bytes.

### Version differences

| Feature | v0 | v1 | v2 | v3 | v4 |
|---------|----|----|----|----|----|
| Header | header1 | header1 | header | header | header |
| Subsongs | ✓ | ✓ | ✓ | ✓ | ✓ |
| Song name | — | — | ✓ | ✓ | ✓ |
| Composer | — | — | ✓ | ✓ | ✓ |
| SpFX table | — | — | — | — | ✓ |
| LevelPuls | — | ✓ | ✓(spfxptr) | — | — |
| Finetune | — | — | — | — | ✓(adds to freq) |
| Hard restart | — | — | — | — | ✓(writes SR on new note) |
| Speed model | decrement | decrement | decrement | increment | increment |
| Note/effect detection | `!fx` | `cnt<0x40` | `cnt<0x40` | `cnt<0x40` | `cnt<0x40` |

- **v0**: No SpFX, no LevelPuls, no finetune, no hard restart. Speed = 70 Hz default.
- **v1**: LevelPuls via `header1.lpulptr`. No song/author strings.
- **v2**: New header format (song name, author). LevelPuls reuses the `spfxptr` field.
- **v3**: No LevelPuls, no SpFX. Speed model uses increment (not decrement). Speed > 0x7F treated as speed 0 (mute).
- **v4**: SpFX table via `header.spfxptr`. Finetune applied per tick. Hard restart on new note.

## Key Design Notes

- EDL → D00 conversion is **one-way** by design: *"Because EDL and D00 is not compatible, you can be sure the D00 cannot be ripped and edited. The editor does not load D00."* — EdLib documentation
- Sequence #000 is special: it is copied to all sequences when the song is cleared (Shift+F1)
- Instrument #000 should remain as a "no sound" default (used by the `6000` cut command)
- The track loop counter (`FFFFXXXX`) counts in WORD steps from track start, so `FFFF0006` skips the first 6 WORDs of the track (FFFF header + SP + 4 sequence entries) and resumes at the 5th sequence entry (0-indexed: #4)
