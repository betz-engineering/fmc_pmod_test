#!/usr/bin/env python3
import argparse

from litex.build.generic_platform import Pins, Subsignal
from litex.soc.cores.bitbang import I2CMaster
from litex.soc.cores.gpio import GPIOTristate
from litex.soc.integration.builder import Builder
from litex_boards.extensions.fmc import FMCExtension
from litex_boards.extensions.pmod import PmodGPIO

# Choose your target board
from litex_boards.targets.digilent_zedboard import BaseSoC


class FMC6xPmod(FMCExtension):
    # Adapter routing, extracted from the KiCad netlist of fmc-pmod-main
    pinout = {
        "a": "LA00_CC_P LA00_CC_N LA03_P    LA03_N    LA02_P    LA02_N    LA04_P    LA04_N",  # PMOD1
        "b": "LA08_N    LA12_N    LA01_CC_N LA06_N    LA12_P    LA01_CC_P LA06_P    LA05_P",  # PMOD2
        "c": "LA05_N    LA09_P    LA09_N    LA14_P    LA10_P    LA10_N    LA13_P    LA13_N",  # PMOD3
        "d": "LA28_P    LA31_P    LA30_P    LA33_P    LA28_N    LA31_N    LA30_N    LA33_N",  # PMOD4
        "e": "LA26_P    LA26_N    LA25_N    LA24_N    LA27_N    LA25_P    LA24_P    LA29_P",  # PMOD5
        "f": "LA14_N    LA17_CC_N LA18_CC_N LA23_N    LA17_CC_P LA18_CC_P LA23_P    LA27_P",  # PMOD6
    }

    def __init__(self, *args, prefix="fmc_pmod", **kwargs):
        """LBL FMC to 6x PMOD adapter board (AL-1877-2689)
        The generated ports are exported as fmc_pmoda to fmc_pmodf.
        Any PMOD extension from litex_boards.extensions.pmod can be plugged into them

            platform.add_extension(FMC6xPmod("LPC"))
            platform.add_extension(PmodUSBUART("fmc_pmodc"))
        """
        self.prefix = prefix
        FMCExtension.__init__(self, *args, **kwargs)

    def define_io(self, platform):
        # FMC management I2C bus (VITA 57.1 SCL/SDA, carrier side) with the IPMI FRU EEPROM (U7, M24C02).
        # Powered from 3P3VAUX, 7-bit address 0x50 | GA[1:0] (GA = 0b00 on the Zedboard -> 0x50).
        return [
            (self.prefix + "_i2c", 0,
                Subsignal("scl", Pins("fmc:IIC_SCL_MAIN")),
                Subsignal("sda", Pins("fmc:IIC_SDA_MAIN")),
                *self.iostandard(platform),
            ),
        ]

    def connector_names(self):
        return [self.prefix + letter for letter in self.pinout]

    def define_connectors(self, platform):
        # Written with the slot name ("fmc"), remapped to the host connector (ex: "LPC").
        return [
            (self.prefix + letter, " ".join(f"fmc:{s}" for s in pins.split()))
            for letter, pins in self.pinout.items()
        ]


class GpioSoc(BaseSoC):
    def __init__(self):
        BaseSoC.__init__(
            self,
            # Most parameters can be found in litex/soc/integration/soc_core.py
            with_rts_reset=True,
            integrated_rom_size=0x10000,
            integrated_main_ram_size=0x10000,
            integrated_sram_size=0x4000,
            cpu_type="vexriscv",
            with_timer=True,
            # Digilent PmodUSBUART on PMODB: RTS RXD TXD CTS GND VCC
            # https://digilent.com/reference/pmod/pmodusbuart/start
            uart_name="usb_uart",
            uart_baudrate=921600,
            with_buttons=False,
            with_switches=True,
            with_led_chaser=True,
        )

        # Export the 6 PMODs from the FMC_TO_PMOD board as GPIOs
        fmc_pmod = FMC6xPmod("LPC")
        self.platform.add_extension(fmc_pmod)

        # FMC I2C bus -> FRU EEPROM
        self.i2c0 = I2CMaster(self.platform.request("fmc_pmod_i2c"), default_dev=True)

        # All 6 PMODs used as 8-bit tristate GPIOs: gpio_a .. gpio_f.
        for c in "abcdef":
            gpio_name = "gpio_" + c
            self.platform.add_extension(
                PmodGPIO("fmc_pmod" + c, name=gpio_name, iostandard="LVCMOS18")
            )
            setattr(self, gpio_name, GPIOTristate(self.platform.request(gpio_name)))

        # Export Zedboard PMODA as GPIO as a reference board
        # We can't connect the PMODs on the FMC board against each other, because the TXB0108
        # bidirectional buffer are not compatible with that:
        #   * very weak 4 kOhm static drive strength
        #   * vs inputs which need to be driven with > 2 mA)
        self.platform.add_extension(
            PmodGPIO("pmoda", name="gpio_ref", iostandard="LVCMOS33")
        )
        self.gpio_ref = GPIOTristate(self.platform.request("gpio_ref"))


# Build --------------------------------------------------------------------------------------------
def main():
    parser = argparse.ArgumentParser(description="CPU and monster GPIO SOC")
    parser.add_argument(
        "--synth", action="store_true", help="Run Vivado, build bitstream"
    )
    parser.add_argument(
        "--flash", action="store_true", help="Load bitstream (to SPI FLASH)"
    )
    parser.add_argument("--load", action="store_true", help="Load bitstream (to SRAM)")
    args = parser.parse_args()

    soc = GpioSoc()
    builder = Builder(
        soc,
        output_dir="build",
        csr_csv="csr.csv",
        compile_software=True,
        compile_gateware=args.synth,
        bios_lto=True,  # link time optimizations
        bios_format="integer",  # printf support: integer, float or double
    )

    if args.load or args.flash:
        prog = soc.platform.create_programmer()

    if args.load:
        prog.load_bitstream(builder.get_bitstream_filename(mode="sram"))
    elif args.flash:
        prog.flash(0, builder.get_bitstream_filename(mode="flash"))
    else:
        builder.build()


if __name__ == "__main__":
    main()
