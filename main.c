#include <bios/boot.h>
#include <bios/command.h>
#include <bios/helpers.h>
#include <bios/readline.h>
#include <generated/csr.h>
#include <generated/git.h>
#include <generated/mem.h>
#include <irq.h>
#include <libbase/console.h>
#include <libbase/uart.h>
#include <stdbool.h>
#include <stdint.h>
#include <stdio.h>
#include <system.h>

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

static void test_handler(int nb_params, char **params) {
    unsigned pass_flags = 0x3f;
    leds_out_write(0);

    puts("\n-----------------------------");
    puts(" FMC-PMOD test");
    puts("-----------------------------");
    puts("Connect ribbon between PMODA on Zedboard and ...");

    for (unsigned i = 0; i <= 5; i++) {
        printf("\nPMOD_FMC%d\n", i + 1);

        do_loopback_test(i, 6, i, &pass_flags);
        do_loopback_test(6, i, i, &pass_flags);
        leds_out_write(pass_flags);
    }

    if (pass_flags == 0x3f)
        printf("\nAll tests PASS\n");
    else
        printf("\n!!! FAIL !!! pass_flags: %02x\n", pass_flags);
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
