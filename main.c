#include <bios/boot.h>
#include <bios/command.h>
#include <bios/helpers.h>
#include <bios/readline.h>
#include <generated/csr.h>
#include <generated/git.h>
#include <generated/mem.h>
#include <irq.h>
#include <libbase/console.h>
#include <libbase/i2c.h>
#include <libbase/uart.h>
#include <stdbool.h>
#include <stdint.h>
#include <stdio.h>
#include <stdlib.h>
#include <system.h>

// FRU image generator (fru_build()), without its stand-alone main()
#define FRU_GEN_NO_MAIN
#include "eeprom/fru_gen.c"

#undef PROMPT
#define PROMPT "\e[92;1mFMC_PMOD\e[0m> "

char buffer[CMD_LINE_BUFFER_SIZE];
char *params[MAX_PARAM];
char *command;
struct command_struct *cmd;
int nb_params;

#define CSR_PAGE_SIZE 0x800
#define DELAY()                                                                                    \
    {                                                                                              \
        for (volatile unsigned j = 0; j <= 0x100; j++)                                             \
            ;                                                                                      \
    }

// Indices for gpio_drive / gpio_read
// 0: PMOD_FMC1
// 1: PMOD_FMC2
// 2: PMOD_FMC3
// 3: PMOD_FMC4
// 4: PMOD_FMC5
// 5: PMOD_FMC6
// 6: PMOD_ZED_A
static void set_oes(unsigned gpio_drive) {
    // Disable all Output Enables
    for (int i = 0; i <= 6; i++)
        csr_write_simple(0x00, CSR_GPIO_A_OE_ADDR + i * CSR_PAGE_SIZE);

    // Enable the OE on the selected PMOD
    csr_write_simple(0xFF, CSR_GPIO_A_OE_ADDR + gpio_drive * CSR_PAGE_SIZE);

    DELAY();
}

static void print_binary(unsigned val, unsigned n_digits) {
    for (int i = n_digits - 1; i >= 0; i--)
        putchar((val & (1 << i)) ? '1' : '0');
}

static void do_loopback_sweep(unsigned gpio_drive, unsigned gpio_read) {
    set_oes(gpio_drive);

    static uint8_t patterns[] = {0x00,
                                 0x01,
                                 0x02,
                                 0x04,
                                 0x08,
                                 0x10,
                                 0x20,
                                 0x40,
                                 0x80,
                                 0b00000011,
                                 0b00001100,
                                 0b00110000,
                                 0b11000000,
                                 0b00000111,
                                 0b00111000,
                                 0b11000000,
                                 0b00001111,
                                 0b11110000};

    for (unsigned i = 0; i < sizeof(patterns); i++) {
        // Drive all possible 8 bit patterns
        csr_write_simple(patterns[i], CSR_GPIO_A_OUT_ADDR + gpio_drive * CSR_PAGE_SIZE);
        DELAY();

        unsigned ret = csr_read_simple(CSR_GPIO_A_IN_ADDR + gpio_read * CSR_PAGE_SIZE);

        print_binary(patterns[i], 8);
        printf("\n");
        print_binary(ret, 8);
        if (ret != patterns[i])
            printf(" FAIL");
        printf("\n\n");
    }
}

// Drives one port, reads back on another. Returns true on success.
// if the test fails, returns false and clears the test_id bit in pass flags.
static bool
do_loopback_test(unsigned gpio_drive, unsigned gpio_read, unsigned test_id, unsigned *pass_flags) {
    set_oes(gpio_drive);

    // Repeat 32 times to be extra sure
    for (unsigned j = 0; j < 32; j++) {
        // Drive all possible 8 bit patterns
        for (unsigned i = 0; i <= 0xFF; i++) {
            csr_write_simple(i, CSR_GPIO_A_OUT_ADDR + gpio_drive * CSR_PAGE_SIZE);
            DELAY();

            // Check the read port reads back the right pattern
            unsigned ret = csr_read_simple(CSR_GPIO_A_IN_ADDR + gpio_read * CSR_PAGE_SIZE);
            if (ret != i) {
                *pass_flags &= ~(1 << test_id);
                printf("FAIL  Port %d --> %d. Pattern: %02x, read %02x\n",
                       gpio_drive,
                       gpio_read,
                       i,
                       ret);
                return false;
            }
        }
    }

    printf("PASS  Drive port %d. Read port %d\n", gpio_drive, gpio_read);
    return true;
}

static void sweep_handler(int nb_params, char **params) { do_loopback_sweep(0, 6); }
define_command(sweep, sweep_handler, "Run PMOD pin sweep", SYSTEM_CMDS);

/*-----------------------------------------------------------------------*/
/* FMC FRU EEPROM (M24C02, 256 B, 16 B pages)                            */
/*-----------------------------------------------------------------------*/
#define FRU_I2C_ADDR 0x50
#define FRU_PAGE_SIZE 16

static unsigned long serial_number = 0;
static bool serial_valid = false;

// ACK polling: wait until the EEPROM finished its internal write cycle (max 5 ms)
static bool eeprom_wait_ready(void) {
    for (unsigned i = 0; i < 1000; i++) {
        if (i2c_poll(FRU_I2C_ADDR))
            return true;
        busy_wait_us(50);
    }
    return false;
}

// Builds the FRU image for `serial`, writes it to the EEPROM and verifies it.
static bool program_fru_eeprom(unsigned long serial) {
    static uint8_t img[FRU_EEPROM_SIZE];
    static uint8_t rb[FRU_EEPROM_SIZE];

    int len = fru_build(img, serial);
    if (len < 0) {
        printf("EEPROM: FRU image does not fit\n");
        return false;
    }
    // Write whole pages, so unused bytes get erased to 0xFF
    len = (len + FRU_PAGE_SIZE - 1) / FRU_PAGE_SIZE * FRU_PAGE_SIZE;

    if (!i2c_poll(FRU_I2C_ADDR)) {
        printf("EEPROM: no ACK from 0x%02x\n", FRU_I2C_ADDR);
        return false;
    }

    for (int a = 0; a < len; a += FRU_PAGE_SIZE) {
        if (!i2c_write(FRU_I2C_ADDR, a, &img[a], FRU_PAGE_SIZE, 1)) {
            printf("EEPROM: write failed at 0x%02x\n", a);
            // Narrow down which phase got NACKed
            eeprom_wait_ready();
            if (!i2c_write(FRU_I2C_ADDR, a, NULL, 0, 1))
                printf("EEPROM: device / memory address NACKed\n");
            else if (!i2c_write(FRU_I2C_ADDR, a, &img[a], 1, 1))
                printf("EEPROM: data byte NACKed -> write protected? (M24C02 WC pin 7 must be low)\n");
            else
                printf("EEPROM: single byte write OK, page write failed\n");
            return false;
        }
        if (!eeprom_wait_ready()) {
            printf("EEPROM: timeout after write at 0x%02x\n", a);
            return false;
        }
    }

    if (!i2c_read(FRU_I2C_ADDR, 0, rb, len, true, 1)) {
        printf("EEPROM: read-back failed\n");
        return false;
    }
    for (int a = 0; a < len; a++) {
        if (rb[a] != img[a]) {
            printf("EEPROM: verify failed at 0x%02x: wrote %02x, read %02x\n", a, img[a], rb[a]);
            return false;
        }
    }

    printf("EEPROM: wrote and verified %d bytes, serial " FRU_SERIAL_FMT "\n", len, serial);
    return true;
}

static void serial_handler(int nb_params, char **params) {
    if (nb_params >= 1) {
        char *end;
        unsigned long v = strtoul(params[0], &end, 0);
        if (*end != 0) {
            printf("Invalid serial number\n");
            return;
        }
        serial_number = v;
        serial_valid = true;
    }
    if (serial_valid)
        printf("Next serial number: " FRU_SERIAL_FMT "\n", serial_number);
    else
        printf("Serial number not set. Usage: serial <number>\n");
}
define_command(serial, serial_handler, "Show / set next FRU serial number", SYSTEM_CMDS);

static void eeprom_handler(int nb_params, char **params) {
    if (!serial_valid) {
        printf("Set the serial number first: serial <number>\n");
        return;
    }
    if (program_fru_eeprom(serial_number))
        serial_number++;
}
define_command(eeprom, eeprom_handler, "Write FRU EEPROM with next serial (no test)", SYSTEM_CMDS);

static void eeprom_dump_handler(int nb_params, char **params) {
    static uint8_t buf[FRU_EEPROM_SIZE] __attribute__((aligned(4)));

    if (!i2c_read(FRU_I2C_ADDR, 0, buf, sizeof(buf), true, 1)) {
        printf("EEPROM: no ACK from 0x%02x\n", FRU_I2C_ADDR);
        return;
    }
    dump_bytes((unsigned int *)buf, sizeof(buf), 0);
    printf("\n");
}
define_command(eeprom_dump, eeprom_dump_handler, "Dump FRU EEPROM contents", SYSTEM_CMDS);

// Returns false if the user pressed 'q' or ESC to abort
static bool wait_key(void) {
    printf("Press any key to continue ('q' to abort) ...");
    char c = readchar();
    printf("\n");
    return c != 'q' && c != 'Q' && c != 0x1b;
}

static void test_handler(int nb_params, char **params) {
    unsigned pass_flags = 0x3f;
    leds_out_write(0);

    puts("\n-----------------------------");
    puts(" FMC-PMOD test");
    puts("-----------------------------");

    if (!serial_valid) {
        printf("Set the serial number first: serial <number>\n");
        return;
    }
    printf("Board serial: " FRU_SERIAL_FMT "\n", serial_number);

    for (unsigned i = 0; i <= 5; i++) {
        printf("\nConnect ribbon between PMODA on Zedboard and PMOD_FMC%d\n", i + 1);
        if (!wait_key()) {
            printf("Aborted\n");
            return;
        }

        do_loopback_test(i, 6, i, &pass_flags);
        do_loopback_test(6, i, i, &pass_flags);
        leds_out_write(pass_flags);
    }

    if (pass_flags != 0x3f) {
        printf("\n!!! FAIL !!! pass_flags: %02x\n", pass_flags);
        printf("EEPROM not written, serial stays at " FRU_SERIAL_FMT "\n", serial_number);
        return;
    }

    printf("\nAll loopback tests PASS\n");
    if (!program_fru_eeprom(serial_number)) {
        printf("\n!!! FAIL !!! EEPROM programming\n");
        return;
    }
    printf("\nBoard " FRU_SERIAL_FMT " PASS\n", serial_number);
    serial_number++;
    printf("Next serial number: " FRU_SERIAL_FMT "\n", serial_number);
}
define_command(test, test_handler, "Run PMOD loopback test", SYSTEM_CMDS);


/*-----------------------------------------------------------------------*/
/* Console service / Main                                                */
/*-----------------------------------------------------------------------*/
int main(void) {
    irq_setmask(0);
    irq_setie(1);

    uart_init();
    hist_init();

    printf("\n%s", PROMPT);

    unsigned i = 0;
    while (1) {
        readline(buffer, CMD_LINE_BUFFER_SIZE);
        if (buffer[0] != 0) {
            printf("\n");
            nb_params = get_param(buffer, &command, params);
            cmd = command_dispatcher(command, nb_params, params);
            if (!cmd)
                printf("Command not found");
        }
        printf("\n%s", PROMPT);
        i++;
    }
    return 0;
}
