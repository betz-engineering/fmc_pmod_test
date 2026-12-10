/*
 * FRU EEPROM image generator for the LBL208 FMC-to-6xPMOD adapter (U7, M24C02, 256 B).
 * Produces the same image as make_fru.py: IPMI FRU v1.0 + VITA 57.1 records,
 * VADJ = 1.8 V (1.71..1.89 V accepted).
 *
 * Library use:   uint8_t img[FRU_EEPROM_SIZE];
 *                int len = fru_build(img, serial);   // len < 0 on error
 *
 * Stand-alone:   cc -O2 -Wall -o fru_gen fru_gen.c
 *                ./fru_gen serial.txt fru.bin
 *   serial.txt holds the last serial number used (created as 0 if missing).
 *   Each run increments it, writes the image for the new serial to fru.bin,
 *   and stores the new value back, so every board gets a unique serial.
 */
#include <stdint.h>
#include <stdio.h>
#include <string.h>

#define FRU_EEPROM_SIZE   256

/* ---- fixed board data ---- */
#define FRU_MANUFACTURER  "Betz Engineering"
#define FRU_PRODUCT       "LBL208 FMC-PMOD"
#define FRU_PART_NUMBER   "LBL208-PMOD-REV1"
#define FRU_FILE_ID       "FRU v1"
#define FRU_SERIAL_DIGITS 6                /* serial number string, e.g. "000042" */
#define FRU_SERIAL_FMT    "%06lu"          /* printf format matching FRU_SERIAL_DIGITS */
#define FRU_MFG_MINUTES   16273440UL       /* minutes since 1996-01-01 00:00 = 2026-12-10 00:00 */

/* ---- DC load figures (10 mV units, mA) ---- */
#define VADJ_NOM          180              /* 1.80 V */
#define VADJ_MIN          171
#define VADJ_MAX          189
#define VADJ_IMAX_MA      50
#define P3V3_NOM          330
#define P3V3_MIN          314
#define P3V3_MAX          346
#define P3V3_IMAX_MA      700              /* 6 PMOD ports x 100 mA + level shifters/LED */
#define LA_SIGNALS_USED   48

static uint8_t cksum(const uint8_t *p, int n)
{
    uint8_t s = 0;
    while (n--)
        s += *p++;
    return (uint8_t)(0u - s);
}

static int put_str(uint8_t *p, const char *s)
{
    int n = (int)strlen(s);
    if (n > 63)
        n = 63;
    p[0] = 0xC0 | (uint8_t)n;              /* type/length: 8-bit ASCII */
    memcpy(p + 1, s, (size_t)n);
    return n + 1;
}

static void put_u16(uint8_t *p, int v)
{
    p[0] = (uint8_t)(v & 0xFF);
    p[1] = (uint8_t)((v >> 8) & 0xFF);
}

/* DC Load (type 0x02) and DC Output (type 0x01) records share the same 13-byte layout */
static int put_dc_record(uint8_t *p, uint8_t type, uint8_t out_num,
                         int v0, int v1, int v2, int ripple_mv, int imin, int imax, int last)
{
    uint8_t *d = p + 5;
    d[0] = out_num & 0x0F;
    put_u16(d + 1, v0);
    put_u16(d + 3, v1);
    put_u16(d + 5, v2);
    put_u16(d + 7, ripple_mv);
    put_u16(d + 9, imin);
    put_u16(d + 11, imax);
    p[0] = type;
    p[1] = (last ? 0x80 : 0x00) | 0x02;
    p[2] = 13;
    p[3] = cksum(d, 13);
    p[4] = cksum(p, 4);
    return 5 + 13;
}

static int put_vita_main(uint8_t *p, int last)
{
    uint8_t *d = p + 5;
    d[0] = 0xA2; d[1] = 0x12; d[2] = 0x00; /* VITA OUI 0x0012A2, LSB first */
    d[3] = 0x01;                           /* subtype 0 (FMC main), version 1 */
    d[4] = (0u << 6) | (0u << 4) | (3u << 2); /* single width, P1 = LPC, P2 not fitted */
    d[5] = 0x00;                           /* clock direction M2C */
    d[6] = LA_SIGNALS_USED;                /* P1 bank A signals */
    d[7] = 0;                              /* P1 bank B signals */
    d[8] = 0;                              /* P2 bank A signals */
    d[9] = 0;                              /* P2 bank B signals */
    d[10] = 0;                             /* P1/P2 GBT transceivers */
    d[11] = 0;                             /* max TCK MHz (JTAG looped back) */
    p[0] = 0xFA;
    p[1] = (last ? 0x80 : 0x00) | 0x02;
    p[2] = 12;
    p[3] = cksum(d, 12);
    p[4] = cksum(p, 4);
    return 5 + 12;
}

/* Decimal, zero padded to at least FRU_SERIAL_DIGITS (no snprintf: not in the firmware libc) */
static void fmt_serial(char *out, unsigned long v)
{
    char tmp[24];
    int n = 0;
    do {
        tmp[n++] = (char)('0' + v % 10);
        v /= 10;
    } while (v);
    while (n < FRU_SERIAL_DIGITS)
        tmp[n++] = '0';
    while (n)
        *out++ = tmp[--n];
    *out = 0;
}

/* Builds the FRU image for one board. Returns its length in bytes (unused bytes set to 0xFF). */
int fru_build(uint8_t img[FRU_EEPROM_SIZE], unsigned long serial);
int fru_build(uint8_t img[FRU_EEPROM_SIZE], unsigned long serial)
{
    char sn[24];
    uint8_t *b;
    int n, mr;

    memset(img, 0xFF, FRU_EEPROM_SIZE);
    fmt_serial(sn, serial);

    /* Board Info Area at offset 8 */
    b = img + 8;
    n = 0;
    b[n++] = 0x01;                          /* format version */
    b[n++] = 0x00;                          /* length, patched below */
    b[n++] = 0x19;                          /* language: English */
    b[n++] = (uint8_t)(FRU_MFG_MINUTES & 0xFF);
    b[n++] = (uint8_t)((FRU_MFG_MINUTES >> 8) & 0xFF);
    b[n++] = (uint8_t)((FRU_MFG_MINUTES >> 16) & 0xFF);
    n += put_str(b + n, FRU_MANUFACTURER);
    n += put_str(b + n, FRU_PRODUCT);
    n += put_str(b + n, sn);
    n += put_str(b + n, FRU_PART_NUMBER);
    n += put_str(b + n, FRU_FILE_ID);
    b[n++] = 0xC1;                          /* end of fields */
    while ((n + 1) % 8)
        b[n++] = 0x00;
    b[1] = (uint8_t)((n + 1) / 8);
    b[n] = cksum(b, n);
    n++;

    /* MultiRecord Area */
    mr = 8 + n;
    n = mr;
    n += put_dc_record(img + n, 0x02, 0, VADJ_NOM, VADJ_MIN, VADJ_MAX, 50, 0, VADJ_IMAX_MA, 0);
    n += put_dc_record(img + n, 0x02, 1, P3V3_NOM, P3V3_MIN, P3V3_MAX, 50, 0, P3V3_IMAX_MA, 0);
    n += put_dc_record(img + n, 0x02, 2, 0, 0, 0, 0, 0, 0, 0);   /* 12P0V unused */
    n += put_dc_record(img + n, 0x01, 3, 0, 0, 0, 0, 0, 0, 0);   /* VIO_B_M2C not supplied */
    n += put_dc_record(img + n, 0x01, 4, 0, 0, 0, 0, 0, 0, 0);   /* VREF_A_M2C not supplied */
    n += put_dc_record(img + n, 0x01, 5, 0, 0, 0, 0, 0, 0, 0);   /* VREF_B_M2C not supplied */
    n += put_vita_main(img + n, 1);
    if (n > FRU_EEPROM_SIZE)
        return -1;

    /* Common Header */
    img[0] = 0x01;                          /* format version */
    img[1] = 0;                             /* internal use: none */
    img[2] = 0;                             /* chassis info: none */
    img[3] = 1;                             /* board info at 8 */
    img[4] = 0;                             /* product info: none */
    img[5] = (uint8_t)(mr / 8);             /* multirecord area */
    img[6] = 0;
    img[7] = cksum(img, 7);
    return n;
}

#ifndef FRU_GEN_NO_MAIN
int main(int argc, char **argv)
{
    uint8_t img[FRU_EEPROM_SIZE];
    unsigned long serial = 0;
    FILE *f;
    int len;

    if (argc != 3) {
        fprintf(stderr, "usage: %s <serial-counter-file> <output.bin>\n", argv[0]);
        return 2;
    }
    f = fopen(argv[1], "r");
    if (f) {
        if (fscanf(f, "%lu", &serial) != 1) {
            fprintf(stderr, "%s: cannot parse serial counter\n", argv[1]);
            fclose(f);
            return 1;
        }
        fclose(f);
    }
    serial++;

    len = fru_build(img, serial);
    if (len < 0) {
        fprintf(stderr, "image does not fit in EEPROM\n");
        return 1;
    }
    f = fopen(argv[2], "wb");
    if (!f || fwrite(img, 1, (size_t)len, f) != (size_t)len) {
        perror(argv[2]);
        return 1;
    }
    fclose(f);

    /* only commit the new serial once the image is written */
    f = fopen(argv[1], "w");
    if (!f) {
        perror(argv[1]);
        return 1;
    }
    fprintf(f, "%lu\n", serial);
    fclose(f);

    printf("serial " FRU_SERIAL_FMT ": wrote %d bytes to %s\n", serial, len, argv[2]);
    return 0;
}
#endif
