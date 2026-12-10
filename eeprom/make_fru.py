#!/usr/bin/env python3
"""Generate the IPMI FRU / VITA 57.1 image for the LBL208 FMC-to-6xPMOD adapter EEPROM (U7, M24C02, 256 B).

Layout (IPMI Platform Management FRU Information Storage Definition v1.0 + ANSI/VITA 57.1):
  Common header -> Board Info Area -> MultiRecord Area
    DC Load   #0 P1 VADJ        (what the ZCU208 system controller uses to pick VADJ_FMC)
    DC Load   #1 P1 3P3V
    DC Load   #2 P1 12P0V       (unused, 0 V / 0 A)
    DC Output #3 P1 VIO_B_M2C   (not supplied by this module, 0 V / 0 A)
    DC Output #4 P1 VREF_A_M2C  (not supplied)
    DC Output #5 P1 VREF_B_M2C  (not supplied)
    VITA 57.1 FMC main definition (OUI 0x0012A2, subtype 0): single width, LPC, no P2.

Usage: make_fru.py --serial SN123 [--vadj 1.8] [-o fru.bin]
"""
import argparse
import datetime as dt
import sys

# ---------------------------------------------------------------- defaults
MANUFACTURER = "Betz Engineering"
PRODUCT = "LBL208 FMC-PMOD"
PART_NUMBER = "LBL208-PMOD-REV1"
FRU_FILE_ID = "FRU v1"

# Current budgets in mA. 3P3V: 6 PMOD ports x 100 mA (Digilent PMOD host guideline) + TXB0108 VCCB + LED.
I3P3V_MAX_MA = 700
IVADJ_MAX_MA = 50          # TXB0108 VCCA x6 + R12/Q1 gate; real draw is a few mA
LA_SIGNALS_USED = 48       # P1 bank A (LA) signals actually routed to the level shifters


def cksum(data):
    return (-sum(data)) & 0xFF


def tl(s):
    b = s.encode("ascii")
    assert len(b) <= 63
    return bytes([0xC0 | len(b)]) + b


def pad_area(body):
    """body excludes checksum; pad so total (body+cksum) is a multiple of 8, then append checksum."""
    body = bytearray(body)
    while (len(body) + 1) % 8:
        body.append(0)
    body[1] = (len(body) + 1) // 8
    body.append(cksum(body))
    return bytes(body)


def board_area(serial, mfg_time):
    minutes = int((mfg_time - dt.datetime(1996, 1, 1)).total_seconds() // 60)
    b = bytearray([0x01, 0x00, 0x19])          # version, length (patched), language = English
    b += minutes.to_bytes(3, "little")
    for f in (MANUFACTURER, PRODUCT, serial, PART_NUMBER, FRU_FILE_ID):
        b += tl(f)
    b.append(0xC1)                              # end of fields
    return pad_area(b)


def u16(v):
    return int(v).to_bytes(2, "little", signed=True)


def dc_load(out, nom_v, min_v, max_v, ripple_mv, imin_ma, imax_ma):
    return 0x02, bytes([out & 0x0F]) + u16(round(nom_v * 100)) + u16(round(min_v * 100)) + \
        u16(round(max_v * 100)) + u16(ripple_mv) + u16(imin_ma) + u16(imax_ma)


def dc_output(out, nom_v, neg_dev_v, pos_dev_v, ripple_mv, imin_ma, imax_ma):
    return 0x01, bytes([out & 0x0F]) + u16(round(nom_v * 100)) + u16(round(neg_dev_v * 100)) + \
        u16(round(pos_dev_v * 100)) + u16(ripple_mv) + u16(imin_ma) + u16(imax_ma)


def vita_fmc_main():
    oui = (0x0012A2).to_bytes(3, "little")
    sub_ver = (0 << 4) | 1                      # subtype 0 = FMC main definition, version 1
    size = (0b00 << 6) | (0b00 << 4) | (0b11 << 2)  # single width, P1 = LPC, P2 = not fitted
    clk_dir = 0x00                              # bit7: 0 = clocks M2C (no clocks used on this module)
    p1_a, p1_b, p2_a, p2_b = LA_SIGNALS_USED, 0, 0, 0
    gbt = 0x00                                  # P1/P2 transceiver counts
    max_tck_mhz = 0                             # JTAG is a TDI->TDO loopback, no TCK load
    return 0xFA, oui + bytes([sub_ver, size, clk_dir, p1_a, p1_b, p2_a, p2_b, gbt, max_tck_mhz])


def multirecord_area(records):
    out = bytearray()
    for i, (rtype, data) in enumerate(records):
        last = 0x80 if i == len(records) - 1 else 0x00
        hdr = bytearray([rtype, last | 0x02, len(data), cksum(data)])
        hdr.append(cksum(hdr))
        out += hdr + data
    return bytes(out)


def build(serial, vadj, vadj_tol, mfg_time):
    board = board_area(serial, mfg_time)
    recs = [
        dc_load(0, vadj, vadj - vadj_tol, vadj + vadj_tol, 50, 0, IVADJ_MAX_MA),
        dc_load(1, 3.30, 3.135, 3.465, 50, 0, I3P3V_MAX_MA),
        dc_load(2, 0, 0, 0, 0, 0, 0),
        dc_output(3, 0, 0, 0, 0, 0, 0),
        dc_output(4, 0, 0, 0, 0, 0, 0),
        dc_output(5, 0, 0, 0, 0, 0, 0),
        vita_fmc_main(),
    ]
    mr = multirecord_area(recs)
    board_off = 1                               # in 8-byte units, right after the common header
    mr_off = board_off + len(board) // 8
    hdr = bytearray([0x01, 0, 0, board_off, 0, mr_off, 0])
    hdr.append(cksum(hdr))
    img = bytes(hdr) + board + mr
    if len(img) > 256:
        sys.exit(f"image is {len(img)} bytes, does not fit in M24C02 (256 B)")
    return img


def main():
    ap = argparse.ArgumentParser(description=__doc__, formatter_class=argparse.RawDescriptionHelpFormatter)
    ap.add_argument("--serial", required=True)
    ap.add_argument("--vadj", type=float, default=1.8, help="nominal VADJ in volts (ZCU208: 1.2/1.5/1.8)")
    ap.add_argument("--vadj-tol", type=float, default=0.09, help="+/- range around nominal accepted (V)")
    ap.add_argument("--date", help="manufacturing date YYYY-MM-DD (default: today)")
    ap.add_argument("--pad", action="store_true", help="pad image to 256 bytes with 0xFF")
    ap.add_argument("-o", "--output", default="fru.bin")
    a = ap.parse_args()
    t = dt.datetime.strptime(a.date, "%Y-%m-%d") if a.date else dt.datetime.now().replace(second=0, microsecond=0)
    img = build(a.serial, a.vadj, a.vadj_tol, t)
    if a.pad:
        img += b"\xFF" * (256 - len(img))
    open(a.output, "wb").write(img)
    print(f"wrote {a.output}: {len(img)} bytes")


if __name__ == "__main__":
    main()
