/* edl2d00 -- compile an EdLib .EDL editor file into a v4 .D00 player file.
 *
 * The EDL is the editor's working set: three 0xFF00-byte segments of
 * fixed-size slots with plenty of slack. The D00 is the compiled delivery
 * format: byte-packed, deduplicated and pointer-indirected. This tool builds
 * the D00 from the segments alone -- no reference file is needed.
 *
 * Verified byte-exact against all 26 reference D00s in the corpus.
 *
 * Usage: edl2d00 input.edl [output.d00]
 *        edl2d00 input.edl -t reference.d00   byte-compare, do not write
 *        edl2d00 input.edl -u [prefix]        dump the raw SEG1/2/3 instead
 */
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <stdint.h>
#include "pkware.h"

#define LE16(p)     ((uint16_t)((p)[0] | ((p)[1] << 8)))

/* ------------------------------------------------------------ EDL geometry */
#define TRACK_SLOT  0x1C70   /* bytes per SEG1 track slot, (0xFFFF / 9) - 1   */
#define SEQ_SLOT    384      /* bytes per SEG2 sequence slot, 170 * 384 = FF00*/
#define NUM_VOICES  9
#define MAX_SEQS    170
#define MAX_ROWS    95       /* rows that fit in one 384-byte slot, (384-2)/4 */
#define INST_SIZE   16
#define SPFX_SIZE   8
#define MAX_SPFX    2048
#define MAX_INST    4096     /* a Cxxx event carries a 12-bit instrument index */

/* SEG3 header fields */
#define S3_INSTPTR  0x6F     /* word: offset of the instrument table in SEG3  */
#define S3_SPFXPTR  0x73     /* word: offset of the SpFX table in SEG3        */
#define S3_VOLUME   0x8B     /* 9 bytes: per-channel volume                   */
#define S3_HDR_LEN  0x6B     /* bytes of SEG3 copied verbatim into the D00    */

/* A run length shares its byte with flag bit 0x2000, so it tops out here. */
#define MAXRUN      0x1F

static uint8_t seg1[PKWARE_SEGMENT_SIZE];
static uint8_t seg2[PKWARE_SEGMENT_SIZE];
static uint8_t seg3[PKWARE_SEGMENT_SIZE];

/* ------------------------------------------------------------ output buffer */
static uint8_t out[PKWARE_SEGMENT_SIZE];
static size_t  outlen;

static void emit(const void* p, size_t n)
{
    if (outlen + n > sizeof(out)) {
        fprintf(stderr, "error: output overflow\n");
        exit(1);
    }
    memcpy(out + outlen, p, n);
    outlen += n;
}

static void emit_w(uint16_t v)
{
    uint8_t b[2] = { (uint8_t)v, (uint8_t)(v >> 8) };
    emit(b, 2);
}

static void emit_zeros(size_t n)
{
    while (n--) {
        uint8_t z = 0;
        emit(&z, 1);
    }
}

static void poke_w(size_t off, uint16_t v)
{
    out[off]     = (uint8_t)v;
    out[off + 1] = (uint8_t)(v >> 8);
}

/* ------------------------------------------------------------- EDL readers */

/* One SEG1 track slot. Layout: FFFF, speed, then (transpose, seqnum) pairs
 * until a FFFF, then the loop-target word. */
typedef struct {
    uint16_t speed;
    uint16_t loop;
    int      n;
    uint16_t transpose[TRACK_SLOT / 4];
    uint16_t seq[TRACK_SLOT / 4];
} track_t;

static int read_track(const uint8_t* s1, int v, track_t* t)
{
    size_t o = (size_t)v * TRACK_SLOT;

    if (LE16(&s1[o]) != 0xFFFF) {
        fprintf(stderr, "error: track %d has no FFFF marker\n", v);
        return -1;
    }
    o += 2;
    t->speed = LE16(&s1[o]);
    o += 2;
    t->n = 0;
    while (LE16(&s1[o]) != 0xFFFF) {
        if (t->n >= (int)(TRACK_SLOT / 4)) {
            fprintf(stderr, "error: track %d order list runs past its slot\n", v);
            return -1;
        }
        t->transpose[t->n] = LE16(&s1[o]);
        t->seq[t->n]       = LE16(&s1[o + 2]);
        t->n++;
        o += 4;
    }
    t->loop = LE16(&s1[o + 2]);
    return 0;
}

/* One SEG2 sequence slot: a row count, then that many (event, param) rows. */
typedef struct {
    int      n;
    uint16_t ev[MAX_ROWS];
    uint16_t pv[MAX_ROWS];
} seq_t;

static void read_seq(const uint8_t* s2, int n, seq_t* s)
{
    size_t base = (size_t)n * SEQ_SLOT;
    int rows = LE16(&s2[base]);

    if (rows > MAX_ROWS) {
        fprintf(stderr, "warning: sequence %d claims %d rows, clamping to %d\n",
                n, rows, MAX_ROWS);
        rows = MAX_ROWS;
    }
    s->n = rows;
    for (int r = 0; r < rows; r++) {
        s->ev[r] = LE16(&s2[base + 2 + r * 4]);
        s->pv[r] = LE16(&s2[base + 4 + r * 4]);
    }
}

/* ----------------------------------------------------------- sequence codec
 *
 * EDL stores one row per tick; the D00 packs a run of identical ticks into a
 * repeat count in the note word's high byte. A row is a tie/rest continuation
 * when its event is F000 and its low param byte matches the previous row's
 * (7E after a note, 00 after a rest).
 *
 * Writes the compiled words, without the trailing FFFF.
 */
static void compile_seq(const seq_t* s, const int* imap)
{
    int i = 0;

    while (i < s->n) {
        uint16_t ev   = s->ev[i];
        uint16_t pv   = s->pv[i];
        uint16_t note = pv & 0x00FF;
        /* Bit 0x2000 is a per-note flag, but it shares the high byte with the
         * repeat count, so it only means anything on a real note. */
        uint16_t flag = (note != 0x00 && note != 0x7E) ? (pv & 0x2000) : 0;
        uint16_t cont = note ? 0x7E : 0x00;
        int j = i + 1, cnt, run;

        while (j < s->n && s->ev[j] == 0xF000 && (s->pv[j] & 0xFF) == cont)
            j++;
        cnt = j - i - 1;
        run = cnt < MAXRUN ? cnt : MAXRUN;

        if (ev == 0x6000) {
            /* Note-off carries its own duration; no separate note word. */
            emit_w((uint16_t)(0x6000 | run));
        } else {
            if (ev != 0xF000) {
                if ((ev & 0xF000) == 0xC000)
                    emit_w((uint16_t)(0xC000 | imap[ev & 0x0FFF]));
                else
                    emit_w(ev);
            }
            emit_w((uint16_t)(flag | (run << 8) | note));
        }

        /* Spill runs longer than one count field into extra words. */
        for (cnt -= run; cnt > 0; ) {
            int k = cnt < MAXRUN + 1 ? cnt : MAXRUN + 1;
            emit_w((uint16_t)(((k - 1) << 8) | cont));
            cnt -= k;
        }
        i = j;
    }
}

/* ------------------------------------------------------------------ convert */
static int convert(void)
{
    static track_t tracks[NUM_VOICES];
    static seq_t   seqs[MAX_SEQS];
    static uint8_t spfx[MAX_SPFX][SPFX_SIZE];
    static int     imap[MAX_INST];
    int order[MAX_INST], ninst = 0;
    int nseq = 0, nspfx = 0;
    uint16_t tpoin[NUM_VOICES];
    size_t tpoin_off, spfx_off, seq_off, inst_off, info_off;
    size_t spfx_base, inst_base;

    /* --- tracks, and the sequence count they imply --- */
    for (int v = 0; v < NUM_VOICES; v++) {
        if (read_track(seg1, v, &tracks[v]) != 0) return -1;
        for (int i = 0; i < tracks[v].n; i++)
            if (tracks[v].seq[i] + 1 > nseq)
                nseq = tracks[v].seq[i] + 1;
    }
    if (nseq > MAX_SEQS) {
        fprintf(stderr, "error: %d sequences exceeds the %d-slot segment\n",
                nseq, MAX_SEQS);
        return -1;
    }
    for (int n = 0; n < nseq; n++)
        read_seq(seg2, n, &seqs[n]);

    /* --- SpFX table, truncated after the last non-blank record --- */
    spfx_base = LE16(&seg3[S3_SPFXPTR]);
    for (int i = 0; i < MAX_SPFX; i++) {
        const uint8_t* r = &seg3[spfx_base + (size_t)i * SPFX_SIZE];
        if (spfx_base + (size_t)(i + 1) * SPFX_SIZE > PKWARE_SEGMENT_SIZE) break;
        memcpy(spfx[i], r, SPFX_SIZE);
        for (int b = 0; b < SPFX_SIZE; b++)
            if (r[b]) { nspfx = i + 1; break; }
    }

    /* --- instrument compaction ---
     * Instrument 0 is always present (it is the channel default), plus every
     * instrument named by a Cxxx event or by byte 0 of a SpFX record. */
    {
        static uint8_t used[MAX_INST];
        memset(used, 0, sizeof(used));
        used[0] = 1;
        for (int n = 0; n < nseq; n++)
            for (int r = 0; r < seqs[n].n; r++)
                if ((seqs[n].ev[r] & 0xF000) == 0xC000)
                    used[seqs[n].ev[r] & 0x0FFF] = 1;
        for (int i = 0; i < nspfx; i++)
            used[spfx[i][0]] = 1;           /* byte 1 of a record is flags */

        memset(imap, 0, sizeof(imap));
        for (int i = 0; i < MAX_INST; i++)
            if (used[i]) { imap[i] = ninst; order[ninst++] = i; }
    }

    /* --- header, copied verbatim, then a placeholder pointer table --- */
    outlen = 0;
    emit(seg3, S3_HDR_LEN);
    emit_zeros(12);

    /* --- track order lists --- */
    for (int v = 0; v < NUM_VOICES; v++) {
        const track_t* t = &tracks[v];
        long last = -1;

        tpoin[v] = (uint16_t)outlen;
        emit_w(t->speed);
        if (t->n == 0) {
            emit_w(0xFFFE);                 /* silent voice: short terminator */
            continue;
        }
        for (int i = 0; i < t->n; i++) {
            if ((long)t->transpose[i] != last) {
                emit_w(t->transpose[i]);
                last = t->transpose[i];
            }
            emit_w(t->seq[i]);
        }
        emit_w(0xFFFF);
        emit_w(t->loop);
    }

    /* --- tpoin block: 9 pointers, per-channel volume, padding, FFFF --- */
    tpoin_off = outlen;
    for (int v = 0; v < NUM_VOICES; v++)
        emit_w(tpoin[v]);
    emit(&seg3[S3_VOLUME], NUM_VOICES);
    emit_zeros(5);
    emit_w(0xFFFF);

    /* --- SpFX table, with the instrument byte remapped ---
     * Trailing zero bytes of the table are trimmed, then six are appended, so
     * the region can be 8N + 4 or 8N + 6 bytes long depending on the last
     * record's contents. */
    spfx_off = outlen;
    if (nspfx) {
        size_t start = outlen, end;
        for (int i = 0; i < nspfx; i++) {
            uint8_t rec[SPFX_SIZE];
            memcpy(rec, spfx[i], SPFX_SIZE);
            rec[0] = (uint8_t)imap[rec[0]];
            emit(rec, SPFX_SIZE);
        }
        for (end = outlen; end > start && out[end - 1] == 0; end--)
            ;
        outlen = end;
        emit_zeros(6);
    }

    /* --- sequences, behind a pointer table patched as we go --- */
    seq_off = outlen;
    emit_zeros((size_t)nseq * 2);
    for (int n = 0; n < nseq; n++) {
        poke_w(seq_off + (size_t)n * 2, (uint16_t)outlen);
        compile_seq(&seqs[n], imap);
        emit_w(0xFFFF);
    }

    /* --- instruments, ascending, plus a blank terminator entry --- */
    inst_off  = outlen;
    inst_base = LE16(&seg3[S3_INSTPTR]);
    for (int i = 0; i < ninst; i++)
        emit(&seg3[inst_base + (size_t)order[i] * INST_SIZE], INST_SIZE);
    emit_zeros(INST_SIZE);

    info_off = outlen;
    emit_w(0xFFFF);

    /* --- patch the header pointer table --- */
    {
        uint16_t ptr[6] = {
            (uint16_t)tpoin_off, (uint16_t)seq_off, (uint16_t)inst_off,
            (uint16_t)info_off,
            (uint16_t)(nspfx ? spfx_off : seq_off),
            0xFFFF
        };
        for (int i = 0; i < 6; i++)
            poke_w(S3_HDR_LEN + (size_t)i * 2, ptr[i]);
    }

    printf("  %d voices, %d sequences, %d instruments, %d SpFX records\n",
           NUM_VOICES, nseq, ninst, nspfx);
    return 0;
}

/* --------------------------------------------------------------------- I/O */
static uint8_t* slurp(const char* path, long* size)
{
    FILE* f = fopen(path, "rb");
    uint8_t* buf;

    if (!f) { perror(path); return NULL; }
    fseek(f, 0, SEEK_END);
    *size = ftell(f);
    fseek(f, 0, SEEK_SET);
    buf = malloc((size_t)*size);
    if (!buf || fread(buf, 1, (size_t)*size, f) != (size_t)*size) {
        fprintf(stderr, "%s: read failed\n", path);
        free(buf);
        fclose(f);
        return NULL;
    }
    fclose(f);
    return buf;
}

/* Decompress an .EDL into the three global segment buffers. */
static int load_edl(const char* edl_path)
{
    long edl_size;
    uint8_t* edl_data = slurp(edl_path, &edl_size);

    if (!edl_data) return -1;
    if (edl_unpack(edl_data, (size_t)edl_size, seg1, seg2, seg3) != 0) {
        fprintf(stderr, "%s: failed to decompress\n", edl_path);
        free(edl_data);
        return -1;
    }
    free(edl_data);
    return 0;
}

/* Write the raw segments as <prefix>.SEG1/.SEG2/.SEG3. This is what the old
 * standalone edl_unpack tool did; the Python prototype and the diagnostic
 * scripts consume these files. */
static int dump_segments(const char* prefix)
{
    const uint8_t* segs[3] = { seg1, seg2, seg3 };

    for (int i = 0; i < 3; i++) {
        char path[544];                      /* prefix (<=512) + ".SEGn" + NUL */
        FILE* f;

        if (snprintf(path, sizeof(path), "%s.SEG%d", prefix, i + 1)
                >= (int)sizeof(path)) {
            fprintf(stderr, "error: output prefix too long\n");
            return -1;
        }
        f = fopen(path, "wb");
        if (!f) { perror(path); return -1; }
        fwrite(segs[i], 1, PKWARE_SEGMENT_SIZE, f);
        fclose(f);
        printf("wrote %s (%d bytes)\n", path, PKWARE_SEGMENT_SIZE);
    }
    return 0;
}

static int edl_to_d00(const char* edl_path, const char* d00_path,
                      const char* ref_path)
{
    FILE* f;

    if (load_edl(edl_path) != 0) return -1;
    if (convert() != 0) return -1;

    if (ref_path) {                          /* self-test against a known D00 */
        long ref_size;
        uint8_t* ref = slurp(ref_path, &ref_size);
        int rc = 0;

        if (!ref) return -1;
        if ((size_t)ref_size == outlen && memcmp(ref, out, outlen) == 0) {
            printf("%s: EXACT (%lu bytes)\n", d00_path, (unsigned long)outlen);
        } else {
            size_t lim = (size_t)ref_size < outlen ? (size_t)ref_size : outlen;
            size_t i = 0;
            while (i < lim && ref[i] == out[i]) i++;
            printf("%s: DIFF at %04lX (ref=%ld got=%lu)\n", d00_path,
                   (unsigned long)i, ref_size, (unsigned long)outlen);
            rc = 1;
        }
        free(ref);
        return rc;
    }

    f = fopen(d00_path, "wb");
    if (!f) { perror(d00_path); return -1; }
    fwrite(out, 1, outlen, f);
    fclose(f);
    printf("wrote %s (%lu bytes)\n", d00_path, (unsigned long)outlen);
    return 0;
}

/* Strip any directory prefix and extension: "a/b/SONG.EDL" -> "SONG". */
static void stem_of(const char* path, char* dst, size_t dstlen)
{
    const char* base = path;
    char* dot;

    for (const char* p = path; *p; p++)
        if (*p == '/' || *p == '\\') base = p + 1;
    snprintf(dst, dstlen, "%s", base);
    dot = strrchr(dst, '.');
    if (dot) *dot = '\0';
}

int main(int argc, char** argv)
{
    const char* edl_path;
    const char* ref_path = NULL;
    char d00_path[512];

    if (argc < 2) {
        fprintf(stderr,
            "Usage: %s input.edl [output.d00]      compile to D00\n"
            "       %s input.edl -t reference.d00  byte-compare, do not write\n"
            "       %s input.edl -u [prefix]       dump raw SEG1/SEG2/SEG3\n",
            argv[0], argv[0], argv[0]);
        return 1;
    }
    edl_path = argv[1];

    if (argc >= 3 && strcmp(argv[2], "-u") == 0) {
        char prefix[512];
        if (argc >= 4)
            snprintf(prefix, sizeof(prefix), "%s", argv[3]);
        else
            stem_of(edl_path, prefix, sizeof(prefix));
        if (load_edl(edl_path) != 0) return 1;
        return dump_segments(prefix) != 0 ? 1 : 0;
    }

    if (argc >= 4 && strcmp(argv[2], "-t") == 0) {
        ref_path = argv[3];
        snprintf(d00_path, sizeof(d00_path), "%s", argv[3]);
    } else if (argc >= 3) {
        snprintf(d00_path, sizeof(d00_path), "%s", argv[2]);
    } else {
        char* dot;
        snprintf(d00_path, sizeof(d00_path), "%s", edl_path);
        dot = strrchr(d00_path, '.');
        if (dot) strcpy(dot, ".d00");
        else strncat(d00_path, ".d00", sizeof(d00_path) - strlen(d00_path) - 1);
    }

    return edl_to_d00(edl_path, d00_path, ref_path) != 0 ? 1 : 0;
}
