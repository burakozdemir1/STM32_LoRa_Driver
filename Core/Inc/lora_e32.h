/*
 * lora_e32.h
 *
 *  Created on: Dec 25, 2025
 *      Author: Burak Ozdemir
 */

#ifndef LORA_E32_H
#define LORA_E32_H

#ifdef __cplusplus
extern "C" {
#endif

#include "stm32f0xx_hal.h"
#include <stdint.h>
#include <stddef.h>

/* ===================== USER CONFIG ===================== */

/**
 * Enable/disable internal logs.
 * Provide your own printf-like function via lora->log_fn.
 */
//#define LORA_E32_ENABLE_LOG 1

/* ===================== TYPES ===================== */

/**
 * E32 working modes (selected via M1/M0 pins).
 * Most E32-like TTL modules map modes as:
 *  Mode0: Normal (M1=0 M0=0)
 *  Mode1: Wake-up (M1=0 M0=1)  -> long preamble to wake a power-saving receiver
 *  Mode2: Power saving (M1=1 M0=0) -> receiver sleeps with periodic listen windows
 *  Mode3: Sleep/Config (M1=1 M0=1) -> RF off; configuration via UART (usually 9600 8N1)
 */
typedef enum
{
    LORA_E32_MODE_NORMAL = 0,
    LORA_E32_MODE_WAKEUP = 1,
    LORA_E32_MODE_POWERSAVE = 2,
    LORA_E32_MODE_SLEEP_CONFIG = 3,
} lora_e32_mode_t;

/**
 * TX power level (abstract). Actual mapping depends on module variant.
 * If you have the datasheet table, you can map these to exact dBm steps.
 */
typedef enum
{
    LORA_E32_PWR_MAX = 0,   /**< Max power (e.g., 30dBm for T30D variants) */
    LORA_E32_PWR_HIGH,
    LORA_E32_PWR_MED,
    LORA_E32_PWR_LOW
} lora_e32_power_t;

/**
 * Air data rate (abstract). Mapping depends on module.
 * We'll keep this as an enum so your application can select "energy vs range" profile.
 */
typedef enum
{
    LORA_E32_AIR_0 = 0,     /**< slowest (max range) */
    LORA_E32_AIR_1,
    LORA_E32_AIR_2,
    LORA_E32_AIR_3,
    LORA_E32_AIR_4,
    LORA_E32_AIR_5,         /**< fastest (shortest time-on-air) */
} lora_e32_airrate_t;

/**
 * UART baud selection for module UART interface (MCU <-> E32).
 * Most E32 config is safest at 9600, and many modules REQUIRE 9600 in Mode3.
 */
typedef enum
{
    LORA_E32_UART_9600 = 0,
    LORA_E32_UART_19200,
    LORA_E32_UART_38400,
    LORA_E32_UART_57600,
    LORA_E32_UART_115200
} lora_e32_uartbaud_t;

/**
 * Configuration fields, corresponding to the 6-byte config frame:
 *   [0]=C0/C1 (write/read opcode)
 *   [1]=ADDH
 *   [2]=ADDL
 *   [3]=SPED (UART+AirRate packed)
 *   [4]=CHAN
 *   [5]=OPTION (power/FEC/wakeup/fixed packed)
 *
 * We store both raw bytes and also friendly fields where possible.
 */
typedef struct
{
    uint16_t addr;                  /**< 0x0000 .. 0xFFFF */
    uint8_t  channel;               /**< raw channel byte */
    lora_e32_uartbaud_t uart_baud;  /**< MCU<->module UART baud (abstract) */
    lora_e32_airrate_t  air_rate;   /**< air data rate (abstract) */
    lora_e32_power_t    power;      /**< power level (abstract) */
    uint8_t fec_enabled;            /**< 0/1 */
    uint16_t wakeup_ms;             /**< wakeup time (approx, abstract mapping) */
    uint8_t fixed_mode;             /**< 0=transparent, 1=fixed (module-dependent) */

    /* Raw bytes (as read from module) */
    uint8_t raw[6];
} lora_e32_config_t;

/**
 * GPIO pins for M0/M1/AUX.
 */
typedef struct
{
    GPIO_TypeDef *m0_port;
    uint16_t      m0_pin;

    GPIO_TypeDef *m1_port;
    uint16_t      m1_pin;

    GPIO_TypeDef *aux_port;
    uint16_t      aux_pin;
} lora_e32_gpio_t;

/**
 * Optional log function: printf-style.
 */
typedef void (*lora_e32_log_fn_t)(const char *fmt, ...);

/**
 * Main handle object.
 * - Provide UART handle
 * - Provide GPIO pins
 * - Optionally provide log function
 * - Library caches current mode to help you enforce proper sequences
 */
typedef struct
{
    UART_HandleTypeDef *huart;
    lora_e32_gpio_t gpio;
    lora_e32_mode_t current_mode;
    lora_e32_log_fn_t log_fn;
} lora_e32_t;

/* ===================== API ===================== */

/** Initialize handle with UART and pins (does not talk to module). */
void lora_e32_attach(lora_e32_t *lora,
                     UART_HandleTypeDef *huart,
                     const lora_e32_gpio_t *gpio,
                     lora_e32_log_fn_t log_fn);

/** Set module mode by driving M0/M1 and waiting AUX ready. */
HAL_StatusTypeDef lora_e32_set_mode(lora_e32_t *lora, lora_e32_mode_t mode, uint32_t timeout_ms);

/** Read config (C1 C1 C1), requires Mode3. */
HAL_StatusTypeDef lora_e32_read_config(lora_e32_t *lora, lora_e32_config_t *out_cfg);

/** Write config (C0 ...), requires Mode3. Optionally verify by reading back. */
HAL_StatusTypeDef lora_e32_write_config(lora_e32_t *lora,
                                        const lora_e32_config_t *cfg_to_write,
                                        uint8_t verify_readback,
                                        lora_e32_config_t *out_readback);

/**
 * Low-power oriented init:
 *  1) Enter Mode3
 *  2) Read current config (optional)
 *  3) Optionally apply new config + verify
 *  4) Switch to requested run mode (Mode0/1/2)
 *
 * If you need maximum battery life on a node, you'd typically end in Mode3 (sleep) after sending.
 */
HAL_StatusTypeDef lora_e32_init_low_power(lora_e32_t *lora,
                                         const lora_e32_config_t *apply_cfg_or_null,
                                         uint8_t do_verify,
                                         lora_e32_mode_t final_mode);

/**
 * Send payload over UART to module and wait for RF completion.
 * Requires Mode0 or Mode1 typically.
 */
HAL_StatusTypeDef lora_e32_send(lora_e32_t *lora,
                               const uint8_t *data,
                               uint16_t len,
                               uint32_t uart_timeout_ms,
                               uint32_t rf_timeout_ms);

/**
 * “Battery node pattern” helper:
 *  - wake (Mode0/1)
 *  - send
 *  - sleep (Mode3)
 *
 * This is the simplest way to keep average current in the µA-range
 * (assuming MCU also enters STOP/STANDBY, and E32 is in Mode3 between sends).
 */
HAL_StatusTypeDef lora_e32_send_then_sleep(lora_e32_t *lora,
                                          lora_e32_mode_t tx_mode, /* Mode0 or Mode1 */
                                          const uint8_t *data,
                                          uint16_t len);

/* ===================== UTILITIES ===================== */

/** Convert mode to human-readable string. */
const char *lora_e32_mode_str(lora_e32_mode_t mode);
void app_send_low_power(void);
void app_init_lora(void);
void LORA_AppInit(void);
void LORA_SendOnce(void);



extern lora_e32_t lora;

#ifdef __cplusplus
}
#endif

#endif /* LORA_E32_H */
