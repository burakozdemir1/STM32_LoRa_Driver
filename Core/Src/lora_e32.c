/*
 * lora_e32.c
 *
 *  Created on: Dec 25, 2025
 *      Author: Burak Ozdemir
 */
#include "lora_e32.h"
#include <string.h>
#include "main.h"


lora_e32_t lora;
#include "lora_e32.h"
#include <string.h>
#define LORA_E32_ENABLE_LOG
/* ===================== INTERNAL LOG ===================== */
#ifdef LORA_E32_ENABLE_LOG
  #define LORA_LOG(l, ...) do { if ((l) && (l)->log_fn) (l)->log_fn(__VA_ARGS__); } while(0)
#else
  #define LORA_LOG(l, ...) do { (void)(l); } while(0)
#endif

/* ===================== GPIO HELPERS ===================== */
static inline void pin_write(GPIO_TypeDef *port, uint16_t pin, uint8_t v)
{
    HAL_GPIO_WritePin(port, pin, v ? GPIO_PIN_SET : GPIO_PIN_RESET);
}

static inline GPIO_PinState pin_read(GPIO_TypeDef *port, uint16_t pin)
{
    return HAL_GPIO_ReadPin(port, pin);
}

/* ===================== UART RX FLUSH ===================== */
static void uart_flush_rx(UART_HandleTypeDef *huart)
{
    __HAL_UART_CLEAR_OREFLAG(huart);
    __HAL_UART_CLEAR_NEFLAG(huart);
    __HAL_UART_CLEAR_FEFLAG(huart);
    __HAL_UART_CLEAR_PEFLAG(huart);

    uint8_t dump;
    while (HAL_UART_Receive(huart, &dump, 1, 5) == HAL_OK) { }
}

/* ===================== AUX WAITERS ===================== */
static HAL_StatusTypeDef wait_aux_high(lora_e32_t *lora, uint32_t timeout_ms)
{
    uint32_t t0 = HAL_GetTick();
    while (pin_read(lora->gpio.aux_port, lora->gpio.aux_pin) == GPIO_PIN_RESET)
    {
        if ((HAL_GetTick() - t0) > timeout_ms) return HAL_TIMEOUT;
    }
    return HAL_OK;
}

static uint8_t saw_aux_low_within(lora_e32_t *lora, uint32_t window_ms)
{
    uint32_t t0 = HAL_GetTick();
    while ((HAL_GetTick() - t0) < window_ms)
    {
        if (pin_read(lora->gpio.aux_port, lora->gpio.aux_pin) == GPIO_PIN_RESET)
            return 1;
    }
    return 0;
}

/* ===================== PACK/UNPACK (SAFE MINIMAL) ===================== */
static void cfg_from_raw(lora_e32_config_t *cfg, const uint8_t raw6[6])
{
    memset(cfg, 0, sizeof(*cfg));
    memcpy(cfg->raw, raw6, 6);
    cfg->addr = ((uint16_t)raw6[1] << 8) | raw6[2];
    cfg->channel = raw6[4];

    if (raw6[3] == 0x1A)
    {
        cfg->uart_baud = LORA_E32_UART_9600;
        cfg->air_rate  = LORA_E32_AIR_2;
    }

    if (raw6[5] == 0x44)
    {
        cfg->power = LORA_E32_PWR_MAX;
        cfg->fec_enabled = 1;
        cfg->wakeup_ms = 1000;
        cfg->fixed_mode = 0;
    }
}

static void cfg_to_raw(uint8_t out6[6], const lora_e32_config_t *cfg, const uint8_t base_raw6[6])
{
    memcpy(out6, base_raw6, 6);
    out6[0] = 0xC0;
    out6[1] = (uint8_t)(cfg->addr >> 8);
    out6[2] = (uint8_t)(cfg->addr & 0xFF);
    out6[4] = cfg->channel;
}

/* ===================== PUBLIC API ===================== */

void lora_e32_attach(lora_e32_t *lora,
                     UART_HandleTypeDef *huart,
                     const lora_e32_gpio_t *gpio,
                     lora_e32_log_fn_t log_fn)
{
    memset(lora, 0, sizeof(*lora));
    lora->huart = huart;
    lora->gpio = *gpio;
    lora->log_fn = log_fn;
    lora->current_mode = LORA_E32_MODE_NORMAL;
}

const char *lora_e32_mode_str(lora_e32_mode_t mode)
{
    switch (mode)
    {
        case LORA_E32_MODE_NORMAL:       return "NORMAL (Mode0)";
        case LORA_E32_MODE_WAKEUP:       return "WAKE-UP (Mode1)";
        case LORA_E32_MODE_POWERSAVE:    return "POWER-SAVING (Mode2)";
        case LORA_E32_MODE_SLEEP_CONFIG: return "SLEEP/CONFIG (Mode3)";
        default:                         return "UNKNOWN";
    }
}

HAL_StatusTypeDef lora_e32_set_mode(lora_e32_t *lora, lora_e32_mode_t mode, uint32_t timeout_ms)
{
    HAL_StatusTypeDef st = wait_aux_high(lora, timeout_ms);
    if (st != HAL_OK) return st;

    uint8_t m1 = 0, m0 = 0;
    switch (mode)
    {
        case LORA_E32_MODE_NORMAL:       m1 = 0; m0 = 0; break;
        case LORA_E32_MODE_WAKEUP:       m1 = 0; m0 = 1; break;
        case LORA_E32_MODE_POWERSAVE:    m1 = 1; m0 = 0; break;
        case LORA_E32_MODE_SLEEP_CONFIG: m1 = 1; m0 = 1; break;
        default: return HAL_ERROR;
    }

    LORA_LOG(lora, "\r\n[LORA] Set Mode => %s (M1=%u M0=%u)\r\n",
             lora_e32_mode_str(mode), m1, m0);

    pin_write(lora->gpio.m1_port, lora->gpio.m1_pin, m1);
    pin_write(lora->gpio.m0_port, lora->gpio.m0_pin, m0);

    if (mode == LORA_E32_MODE_SLEEP_CONFIG) HAL_Delay(50);
    else HAL_Delay(2);

    st = wait_aux_high(lora, timeout_ms);
    if (st != HAL_OK) return st;

    lora->current_mode = mode;

    if (mode == LORA_E32_MODE_SLEEP_CONFIG)
        uart_flush_rx(lora->huart);

    return HAL_OK;
}

HAL_StatusTypeDef lora_e32_read_config(lora_e32_t *lora, lora_e32_config_t *out_cfg)
{
    if (lora->current_mode != LORA_E32_MODE_SLEEP_CONFIG)
    {
        LORA_LOG(lora, "[LORA] ERROR: read_config requires Mode3\r\n");
        return HAL_ERROR;
    }

    uint8_t cmd[3] = {0xC1, 0xC1, 0xC1};
    uint8_t raw6[6] = {0};

    LORA_LOG(lora, "[LORA] Read CONFIG (C1 C1 C1)\r\n");

    HAL_StatusTypeDef st = HAL_UART_Transmit(lora->huart, cmd, sizeof(cmd), 300);
    if (st != HAL_OK) return st;

    st = HAL_UART_Receive(lora->huart, raw6, sizeof(raw6), 1500);
    if (st != HAL_OK) return st;

    cfg_from_raw(out_cfg, raw6);

    LORA_LOG(lora, "[LORA] CONFIG RAW: %02X %02X %02X %02X %02X %02X\r\n",
             raw6[0],raw6[1],raw6[2],raw6[3],raw6[4],raw6[5]);

    return HAL_OK;
}

HAL_StatusTypeDef lora_e32_write_config(lora_e32_t *lora,
                                        const lora_e32_config_t *cfg_to_write,
                                        uint8_t verify_readback,
                                        lora_e32_config_t *out_readback)
{
    if (lora->current_mode != LORA_E32_MODE_SLEEP_CONFIG)
    {
        LORA_LOG(lora, "[LORA] ERROR: write_config requires Mode3\r\n");
        return HAL_ERROR;
    }

    lora_e32_config_t base;
    HAL_StatusTypeDef st = lora_e32_read_config(lora, &base);
    if (st != HAL_OK) return st;

    uint8_t out6[6];
    cfg_to_raw(out6, cfg_to_write, base.raw);

    LORA_LOG(lora, "[LORA] Write CONFIG (C0..)\r\n");
    LORA_LOG(lora, "[LORA] NEW RAW: %02X %02X %02X %02X %02X %02X\r\n",
             out6[0],out6[1],out6[2],out6[3],out6[4],out6[5]);

    st = HAL_UART_Transmit(lora->huart, out6, sizeof(out6), 600);
    if (st != HAL_OK) return st;

    st = wait_aux_high(lora, 1000);
    if (st != HAL_OK) return st;

    HAL_Delay(50);
    uart_flush_rx(lora->huart);

    if (!verify_readback) return HAL_OK;

    lora_e32_config_t rb;
    st = lora_e32_read_config(lora, &rb);
    if (st != HAL_OK) return st;

    if (out_readback) *out_readback = rb;

    return (memcmp(out6, rb.raw, 6) == 0) ? HAL_OK : HAL_ERROR;
}

HAL_StatusTypeDef lora_e32_init_low_power(lora_e32_t *lora,
                                         const lora_e32_config_t *apply_cfg_or_null,
                                         uint8_t do_verify,
                                         lora_e32_mode_t final_mode)
{
    LORA_LOG(lora, "\r\n================ LORA INIT (LOW POWER) ================\r\n");

    HAL_StatusTypeDef st = lora_e32_set_mode(lora, LORA_E32_MODE_SLEEP_CONFIG, 1000);
    if (st != HAL_OK) return st;

    lora_e32_config_t before;
    st = lora_e32_read_config(lora, &before);
    if (st != HAL_OK) return st;

    if (apply_cfg_or_null)
    {
        lora_e32_config_t rb;
        st = lora_e32_write_config(lora, apply_cfg_or_null, do_verify, &rb);
        if (st != HAL_OK) return st;
    }

    st = lora_e32_set_mode(lora, final_mode, 1000);
    if (st != HAL_OK) return st;

    LORA_LOG(lora, "================ LORA INIT DONE ================\r\n\r\n");
    return HAL_OK;
}

HAL_StatusTypeDef lora_e32_send(lora_e32_t *lora,
                               const uint8_t *data,
                               uint16_t len,
                               uint32_t uart_timeout_ms,
                               uint32_t rf_timeout_ms)
{
    if (lora->current_mode != LORA_E32_MODE_NORMAL &&
        lora->current_mode != LORA_E32_MODE_WAKEUP)
    {
        LORA_LOG(lora, "[LORA] ERROR: send requires Mode0 or Mode1\r\n");
        return HAL_ERROR;
    }

    HAL_StatusTypeDef st = wait_aux_high(lora, 500);
    if (st != HAL_OK) return st;

    LORA_LOG(lora, "\r\n[LORA] TX (%s) len=%u\r\n", lora_e32_mode_str(lora->current_mode), len);

    st = HAL_UART_Transmit(lora->huart, (uint8_t*)data, len, uart_timeout_ms);
    if (st != HAL_OK) return st;

    uint8_t sawLow = saw_aux_low_within(lora, 200);
    LORA_LOG(lora, "[LORA] AUX busy (LOW) seen? %s\r\n", sawLow ? "YES" : "NO");

    st = wait_aux_high(lora, rf_timeout_ms);
    if (st != HAL_OK) return st;

    LORA_LOG(lora, "[LORA] TX complete\r\n");
    return HAL_OK;
}

HAL_StatusTypeDef lora_e32_send_then_sleep(lora_e32_t *lora,
                                          lora_e32_mode_t tx_mode,
                                          const uint8_t *data,
                                          uint16_t len)
{
    HAL_StatusTypeDef st = lora_e32_set_mode(lora, tx_mode, 1000);
    if (st != HAL_OK) return st;

    st = lora_e32_send(lora, data, len, 1000, 2000);
    if (st != HAL_OK) return st;

    st = lora_e32_set_mode(lora, LORA_E32_MODE_SLEEP_CONFIG, 1000);
    if (st != HAL_OK) return st;

    return HAL_OK;
}
