# Functional test of FMC-PMOD
FMC-PMOD is a PCB used at LBNL to break out 6 PMOD ports from a standard Low Pin Count FMC connector.

The board was tested after production by installing it on a Digilent Zedboard. Each PMOD port to be tested was connected to the Zedboards JA1 PMOD with 1:1 ribbon cable.

The firmware does a loopback test, driving all 256 patterns and verifying them in both directions.

This repo holds the LiteX based SOC, which exposes all the PMOD ports (6 on the FMC-PMOD DUT and 1 on the Zedboard) as GPIOs.

It also holds the firmware which carries out the loopback test and programs the EEPROM with a FRU on success.

# Hardware
After loading the .bit file, LiteX bios is running on the SoC. The console can be reached by connecting a [Pmod USBUART](https://digilent.com/reference/pmod/pmodusbuart/start) (or a FTDI cable) to the JB1 PMOD of the Zedboard.

![Hardware setup](setup.jpg)

# Usage
Assuming [LiteX 2026.08](https://github.com/enjoy-digital/litex#try-it-in-ten-minutes) or later is installed in your python environment

```bash
# Synthesize .bit file (needs Vivado)
python fmc_pmod_test.py --synth

# Load .bit file on Zedboard
python fmc_pmod_test.py --load

# Now the LEDs on the Zedboard should start blinking

# Compile firmware
make

# Connect to LiteX bios (through Pmod USBUART)
make term

# Bootload the firmware by typing this into the bios
reboot

# Run loopback test
FMC_PMOD> test

-----------------------------
 FMC-PMOD test
-----------------------------
Board serial: 001001

Connect ribbon between PMODA on Zedboard and PMOD_FMC1
Press any key to continue ('q' to abort) ...
PASS  Drive port 0. Read port 6
PASS  Drive port 6. Read port 0

Connect ribbon between PMODA on Zedboard and PMOD_FMC2
Press any key to continue ('q' to abort) ...
PASS  Drive port 1. Read port 6
PASS  Drive port 6. Read port 1

Connect ribbon between PMODA on Zedboard and PMOD_FMC3
Press any key to continue ('q' to abort) ...
PASS  Drive port 2. Read port 6
PASS  Drive port 6. Read port 2

Connect ribbon between PMODA on Zedboard and PMOD_FMC4
Press any key to continue ('q' to abort) ...
PASS  Drive port 3. Read port 6
PASS  Drive port 6. Read port 3

Connect ribbon between PMODA on Zedboard and PMOD_FMC5
Press any key to continue ('q' to abort) ...
PASS  Drive port 4. Read port 6
PASS  Drive port 6. Read port 4

Connect ribbon between PMODA on Zedboard and PMOD_FMC6
Press any key to continue ('q' to abort) ...
PASS  Drive port 5. Read port 6
PASS  Drive port 6. Read port 5

All loopback tests PASS
EEPROM: wrote and verified 208 bytes, serial 001001

Board 001001 PASS
Next serial number: 001002

FMC_PMOD> 
```

Modify `eeprom/fru_gen.c` to specify the information written into the EEPROM.

Note that a jumper needs to be installed on J2 on the FMC-PMOD to disable the EEPROM write protection.