#include "cart_bus.h"

#include "hardware/clocks.h"
#include "hardware/gpio.h"
#include "hardware/pio.h"
#include "pico/stdlib.h"

#include "cart_bus.pio.h"

// Both PIO programs spend exactly 5 PIO cycles per bus clock.
#define PIO_CYCLES_PER_BUS_CLOCK 5u

// Time CLK is held high between an NTR command and its reply. GBATEK gives
// gap1 values up to 0x657 clocks for 1T-ROM (~400 us at 4.2 MHz); 1 ms is a
// generous bring-up value. Tune on hardware with a logic analyser.
#define NTR_GAP_US 1000u

// Upper bound on CTR status-byte polls before giving up (~0.1 s at 4 MHz,
// including per-poll overhead).
#define CTR_STATUS_POLL_LIMIT 100000u

#define CTR_STATUS_READY 0x01

typedef enum { MODE_IDLE, MODE_TX, MODE_RX } bus_mode_t;

static PIO s_pio = pio0;
static uint s_sm;
static uint s_tx_offset, s_rx_offset;
static pio_sm_config s_tx_cfg, s_rx_cfg;
static bus_mode_t s_mode = MODE_IDLE;

static void bus_stop(void) {
    pio_sm_set_enabled(s_pio, s_sm, false);
    s_mode = MODE_IDLE;
}

static void bus_enter(bus_mode_t mode) {
    if (s_mode == mode) return;
    pio_sm_set_enabled(s_pio, s_sm, false);
    if (mode == MODE_TX) {
        pio_sm_init(s_pio, s_sm, s_tx_offset, &s_tx_cfg);
        pio_sm_set_consecutive_pindirs(s_pio, s_sm, PIN_DAT_BASE, 8, true);
    } else {
        // Release DAT before the card starts driving it.
        pio_sm_set_consecutive_pindirs(s_pio, s_sm, PIN_DAT_BASE, 8, false);
        pio_sm_init(s_pio, s_sm, s_rx_offset, &s_rx_cfg);
    }
    pio_sm_set_enabled(s_pio, s_sm, true);
    s_mode = mode;
}

static void bus_write(const uint8_t *buf, size_t len) {
    bus_enter(MODE_TX);
    for (size_t i = 0; i < len; i++) {
        pio_sm_put_blocking(s_pio, s_sm, buf[i]);
    }
    // An empty TX FIFO only means the last byte was pulled, not clocked out.
    // Wait for the SM to stall on its next `pull`. TXSTALL is set again on
    // every stalled cycle, so clearing it after the FIFO drains is race-free.
    while (!pio_sm_is_tx_fifo_empty(s_pio, s_sm)) tight_loop_contents();
    const uint32_t stall = 1u << (PIO_FDEBUG_TXSTALL_LSB + s_sm);
    s_pio->fdebug = stall;
    while (!(s_pio->fdebug & stall)) tight_loop_contents();
}

static void bus_read(uint8_t *buf, size_t len) {
    if (len == 0) return;
    bus_enter(MODE_RX);
    pio_sm_put_blocking(s_pio, s_sm, (uint32_t)(len - 1));
    for (size_t i = 0; i < len; i++) {
        buf[i] = (uint8_t)pio_sm_get_blocking(s_pio, s_sm);
    }
}

static void clk_drive(bool high) {
    pio_sm_set_pins_with_mask(s_pio, s_sm, high ? (1u << PIN_CLK) : 0u,
                              1u << PIN_CLK);
}

void cart_bus_init(void) {
    gpio_init(PIN_RCS); gpio_set_dir(PIN_RCS, GPIO_OUT); gpio_put(PIN_RCS, 0);
    gpio_init(PIN_RST); gpio_set_dir(PIN_RST, GPIO_OUT); gpio_put(PIN_RST, 0);
    // External pull-up on the MOSFET gate keeps the slot off until this runs.
    gpio_init(PIN_PWR); gpio_set_dir(PIN_PWR, GPIO_OUT); gpio_put(PIN_PWR, 1);
    gpio_init(PIN_DET); gpio_set_dir(PIN_DET, GPIO_IN); gpio_pull_up(PIN_DET);

    s_sm = (uint)pio_claim_unused_sm(s_pio, true);
    s_tx_offset = pio_add_program(s_pio, &cart_tx_program);
    s_rx_offset = pio_add_program(s_pio, &cart_rx_program);

    s_tx_cfg = cart_tx_program_get_default_config(s_tx_offset);
    sm_config_set_out_pins(&s_tx_cfg, PIN_DAT_BASE, 8);
    sm_config_set_sideset_pins(&s_tx_cfg, PIN_CLK);
    sm_config_set_out_shift(&s_tx_cfg, true, false, 32);  // LSB first, manual pull

    s_rx_cfg = cart_rx_program_get_default_config(s_rx_offset);
    sm_config_set_in_pins(&s_rx_cfg, PIN_DAT_BASE);
    sm_config_set_sideset_pins(&s_rx_cfg, PIN_CLK);
    sm_config_set_in_shift(&s_rx_cfg, false, true, 8);    // byte lands in bits 7..0
    sm_config_set_out_shift(&s_rx_cfg, true, false, 32);

    for (uint i = 0; i < 8; i++) {
        pio_gpio_init(s_pio, PIN_DAT_BASE + i);
        gpio_disable_pulls(PIN_DAT_BASE + i);
    }
    pio_gpio_init(s_pio, PIN_CLK);
    pio_sm_set_consecutive_pindirs(s_pio, s_sm, PIN_CLK, 1, true);
    pio_sm_set_consecutive_pindirs(s_pio, s_sm, PIN_DAT_BASE, 8, false);

    cart_bus_set_clock_hz(4000000);
    cart_power_off();
}

void cart_bus_set_clock_hz(uint32_t hz) {
    float div = (float)clock_get_hz(clk_sys) / ((float)PIO_CYCLES_PER_BUS_CLOCK * (float)hz);
    if (div < 1.0f) div = 1.0f;
    sm_config_set_clkdiv(&s_tx_cfg, div);
    sm_config_set_clkdiv(&s_rx_cfg, div);
    bus_stop();  // next transfer re-inits the SM with the new divider
}

bool cart_inserted(void) {
    return gpio_get(PIN_DET) == 0;
}

void cart_power_on(void) {
    bus_stop();
    pio_sm_set_consecutive_pindirs(s_pio, s_sm, PIN_DAT_BASE, 8, false);
    gpio_put(PIN_RST, 0);
    gpio_put(PIN_RCS, 0);
    clk_drive(false);

    gpio_put(PIN_PWR, 0);   // VCC on
    sleep_ms(10);           // let VCC settle with every input low
    gpio_put(PIN_RCS, 1);   // deselect
    clk_drive(true);        // CLK idles high
    sleep_ms(10);           // reset held with the card powered
    gpio_put(PIN_RST, 1);   // release reset (one-way on real hardware)
    sleep_ms(50);           // GBATEK: NAND carts want >= 20 ms after reset
}

void cart_power_off(void) {
    bus_stop();
    pio_sm_set_consecutive_pindirs(s_pio, s_sm, PIN_DAT_BASE, 8, false);
    gpio_put(PIN_RCS, 0);
    gpio_put(PIN_RST, 0);
    clk_drive(false);
    gpio_put(PIN_PWR, 1);   // VCC off
}

void ntr_command(const uint8_t cmd[8], uint8_t *reply, size_t len) {
    gpio_put(PIN_RCS, 0);
    bus_write(cmd, 8);
    if (len > 0) {
        sleep_us(NTR_GAP_US);  // CLK parked high during the gap
        bus_read(reply, len);
    }
    gpio_put(PIN_RCS, 1);
    sleep_us(10);
}

bool ctr_command(const uint8_t cmd[16], uint8_t *reply, size_t len,
                 uint8_t *last_status) {
    bool ok = true;
    uint8_t status = 0;

    gpio_put(PIN_RCS, 0);
    bus_write(cmd, 16);
    if (len > 0) {
        uint32_t polls = 0;
        do {
            bus_read(&status, 1);
        } while (status != CTR_STATUS_READY && ++polls < CTR_STATUS_POLL_LIMIT);

        if (status == CTR_STATUS_READY) {
            bus_read(reply, len);
        } else {
            ok = false;
        }
    }
    gpio_put(PIN_RCS, 1);
    sleep_us(10);

    if (last_status) *last_status = status;
    return ok;
}
