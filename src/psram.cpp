#include "psram.h"
#include "definitions.h"
#include "hardware/structs/qmi.h"
#include "hardware/gpio.h"
#include "hardware/sync.h"
#include "pico/platform.h"

/* Direct-mode serial clock divisor: clk_sys / 30 = 5 MHz at 150 MHz, well
   inside the 0x03 read limit, so no RX delay tuning is needed. */
#define PSRAM_DIRECT_CLKDIV  30u

#define TX_SINGLE(b)  ((uint32_t)(b))
#define TX_QUAD(b)    ((QMI_DIRECT_TX_IWIDTH_VALUE_Q << QMI_DIRECT_TX_IWIDTH_LSB) | \
                       QMI_DIRECT_TX_OE_BITS | (uint32_t)(b))

/* Everything below runs while XIP (flash) access is suspended, so every
   function it calls must live in RAM and touch no flash constants. */

static uint8_t __no_inline_not_in_flash_func(qmi_xfer)(uint32_t tx) {
    qmi_hw->direct_tx = tx;
    while (qmi_hw->direct_csr & QMI_DIRECT_CSR_RXEMPTY_BITS)
        ;
    return (uint8_t)qmi_hw->direct_rx;
}

static void __no_inline_not_in_flash_func(cs1)(bool assert) {
    while (qmi_hw->direct_csr & QMI_DIRECT_CSR_BUSY_BITS)
        ;
    if (assert)
        hw_set_bits(&qmi_hw->direct_csr, QMI_DIRECT_CSR_ASSERT_CS1N_BITS);
    else
        hw_clear_bits(&qmi_hw->direct_csr, QMI_DIRECT_CSR_ASSERT_CS1N_BITS);
}

static void __no_inline_not_in_flash_func(short_delay)() {
    for (volatile int i = 0; i < 2000; i++)
        ;
}

static bool __no_inline_not_in_flash_func(psram_probe_ram)(psram_probe_t *r) {
    uint32_t irq   = save_and_disable_interrupts();
    uint32_t saved = qmi_hw->direct_csr;

    qmi_hw->direct_csr = (PSRAM_DIRECT_CLKDIV << QMI_DIRECT_CSR_CLKDIV_LSB) |
                         QMI_DIRECT_CSR_EN_BITS;
    while (qmi_hw->direct_csr & QMI_DIRECT_CSR_BUSY_BITS)
        ;

    /* Exit QPI (sent in quad; ignored if the chip is already in SPI mode) */
    cs1(true);  qmi_xfer(TX_QUAD(0xF5));  cs1(false);

    /* Reset enable + reset */
    cs1(true);  qmi_xfer(TX_SINGLE(0x66)); cs1(false);
    cs1(true);  qmi_xfer(TX_SINGLE(0x99)); cs1(false);
    short_delay();

    /* Read ID */
    cs1(true);
    qmi_xfer(TX_SINGLE(0x9F));
    for (int i = 0; i < 3; i++)
        qmi_xfer(TX_SINGLE(0x00));
    for (int i = 0; i < PSRAM_ID_LEN; i++)
        r->id[i] = qmi_xfer(TX_SINGLE(0xFF));
    cs1(false);

    /* Quad write (1-4-4) of the pattern at address 0 */
    cs1(true);
    qmi_xfer(TX_SINGLE(0x38));
    for (int i = 0; i < 3; i++)
        qmi_xfer(TX_QUAD(0x00));
    for (int i = 0; i < PSRAM_PATTERN_LEN; i++)
        qmi_xfer(TX_QUAD(r->wrote[i]));
    cs1(false);

    /* Single read (1-1-1) back from address 0 */
    cs1(true);
    qmi_xfer(TX_SINGLE(0x03));
    for (int i = 0; i < 3; i++)
        qmi_xfer(TX_SINGLE(0x00));
    for (int i = 0; i < PSRAM_PATTERN_LEN; i++)
        r->read[i] = qmi_xfer(TX_SINGLE(0xFF));
    cs1(false);

    qmi_hw->direct_csr = saved;
    restore_interrupts(irq);

    bool match = true;
    for (int i = 0; i < PSRAM_PATTERN_LEN; i++)
        if (r->read[i] != r->wrote[i])
            match = false;
    return match;
}

bool psram_probe(psram_probe_t *r) {
    /* Each data line gets a walking 1 and a walking 0 (nibble bit n = SDn),
       plus 0x5A/0xA5 to catch adjacent shorts. */
    static const uint8_t pattern[PSRAM_PATTERN_LEN] =
        {0x11, 0x22, 0x44, 0x88, 0xEE, 0xDD, 0x5A, 0xA5};
    for (int i = 0; i < PSRAM_PATTERN_LEN; i++)
        r->wrote[i] = pattern[i];   /* copy to RAM before XIP is suspended */

    gpio_set_function(PIN_PSRAM_CS, GPIO_FUNC_XIP_CS1);
    return psram_probe_ram(r);
}
