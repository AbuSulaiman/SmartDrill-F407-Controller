/* SmartDrill F407 - main (safety hardened)
 *
 * Changes vs. the previous main.c:
 *  - PA5 (triac gate driver) is forced LOW as the very first action after
 *    reset and in every fault / error path (Gate_ForceOff()).
 *  - Fault handlers (NMI/HardFault/MemManage/BusFault/UsageFault) drive PA5
 *    low and stop; the IWDG started in touch_ui_run() then resets the MCU.
 *  - Error_Handler() now also forces PA5 low (it used to touch PA6/PC3 only).
 *  - The unused touch_pressed/raw_x/raw_y variables and the stray PC6 setup
 *    were removed; PC5 (TOUCH_IRQ) is configured in touch_ui.c.
 *
 * NOTE: stm32f4xx_it.c, gpio.c, tim.c, motor_control.c, xpt2046.c,
 * control_diag.c, gate_base_test.c and font8x16.c must stay OUT of the build
 * (duplicate symbols, and gpio.c would drive TRIAC_TRIG/PA5 HIGH).
 */
#include "main.h"
#include "fsmc.h"
#include "ili9341.h"
#include "spi.h"
#include <stdio.h>

/* Set to 0 if PA6/PC3 are wired to something that must not be driven
 * (see the V33 note in control_diag.c about PA6/PA7). */
#ifndef INHIBIT_LEGACY_GATE_PINS
#define INHIBIT_LEGACY_GATE_PINS 1
#endif

volatile uint32_t boot_stage;
volatile uint32_t boot_error;
volatile uint32_t touch_errors;

void touch_ui_run(void) __attribute__((noreturn));
void Gate_ForceOff(void);

/* Register-level on purpose: usable from fault handlers, no HAL state needed.
 * ODR is cleared BEFORE the pin becomes an output, so no glitch is produced. */
void Gate_ForceOff(void)
{
    __HAL_RCC_GPIOA_CLK_ENABLE();
    GPIOA->BSRR = (uint32_t)GPIO_PIN_5 << 16;                 /* ODR5 = 0        */
    GPIOA->OTYPER &= ~(uint32_t)GPIO_PIN_5;                   /* push-pull       */
    GPIOA->MODER = (GPIOA->MODER & ~(3UL << (5U * 2U))) | (1UL << (5U * 2U));
}

#if INHIBIT_LEGACY_GATE_PINS
static void inhibit_legacy_gate(void)
{
    __HAL_RCC_GPIOA_CLK_ENABLE();
    __HAL_RCC_GPIOC_CLK_ENABLE();
    GPIO_InitTypeDef g = {0};
    GPIOA->BSRR = (uint32_t)GPIO_PIN_6 << 16;
    GPIOC->BSRR = (uint32_t)GPIO_PIN_3 << 16;
    g.Mode = GPIO_MODE_OUTPUT_PP;
    g.Pull = GPIO_NOPULL;
    g.Speed = GPIO_SPEED_FREQ_LOW;
    g.Pin = GPIO_PIN_6;
    HAL_GPIO_Init(GPIOA, &g);
    g.Pin = GPIO_PIN_3;
    HAL_GPIO_Init(GPIOC, &g);
}
#endif

static void safe_state(void)
{
    Gate_ForceOff();
#if INHIBIT_LEGACY_GATE_PINS
    inhibit_legacy_gate();
#endif
}

uint16_t touch_read(uint8_t command)
{
    uint8_t tx[3] = {command, 0, 0}, rx[3] = {0};
    HAL_GPIO_WritePin(GPIOB, GPIO_PIN_12, GPIO_PIN_RESET);
    HAL_StatusTypeDef status = HAL_SPI_TransmitReceive(&hspi2, tx, rx, 3, 5);
    HAL_GPIO_WritePin(GPIOB, GPIO_PIN_12, GPIO_PIN_SET);
    if (status != HAL_OK) { touch_errors++; return 0; }
    return (uint16_t)(((((uint16_t)rx[1] << 8) | (uint16_t)rx[2]) >> 3) & 0x0FFFu);
}

static void clock_init(void)
{
    RCC_OscInitTypeDef o = {0};
    RCC_ClkInitTypeDef c = {0};

    __HAL_RCC_PWR_CLK_ENABLE();
    __HAL_PWR_VOLTAGESCALING_CONFIG(PWR_REGULATOR_VOLTAGE_SCALE1);

    o.OscillatorType = RCC_OSCILLATORTYPE_HSI;
    o.HSIState = RCC_HSI_ON;
    o.HSICalibrationValue = RCC_HSICALIBRATION_DEFAULT;
    o.PLL.PLLState = RCC_PLL_ON;
    o.PLL.PLLSource = RCC_PLLSOURCE_HSI;
    o.PLL.PLLM = 8;
    o.PLL.PLLN = 168;
    o.PLL.PLLP = RCC_PLLP_DIV2;
    o.PLL.PLLQ = 7;
    if (HAL_RCC_OscConfig(&o) != HAL_OK) Error_Handler();

    c.ClockType = RCC_CLOCKTYPE_SYSCLK | RCC_CLOCKTYPE_HCLK |
                  RCC_CLOCKTYPE_PCLK1 | RCC_CLOCKTYPE_PCLK2;
    c.SYSCLKSource = RCC_SYSCLKSOURCE_PLLCLK;
    c.AHBCLKDivider = RCC_SYSCLK_DIV1;
    c.APB1CLKDivider = RCC_HCLK_DIV4;
    c.APB2CLKDivider = RCC_HCLK_DIV2;
    if (HAL_RCC_ClockConfig(&c, FLASH_LATENCY_5) != HAL_OK) Error_Handler();
}

int main(void)
{
    SCB->VTOR = FLASH_BASE;
    __DSB(); __ISB();
    safe_state();                      /* gate OFF before anything else */
    boot_stage = 1;
    HAL_Init();
    boot_stage = 2;
    clock_init();
    HAL_Delay(100);

    __HAL_RCC_GPIOB_CLK_ENABLE();
    GPIO_InitTypeDef g = {0};
    HAL_GPIO_WritePin(GPIOB, GPIO_PIN_12, GPIO_PIN_SET);
    g.Pin = GPIO_PIN_12; g.Mode = GPIO_MODE_OUTPUT_PP;
    g.Pull = GPIO_NOPULL; g.Speed = GPIO_SPEED_FREQ_LOW;
    HAL_GPIO_Init(GPIOB, &g);          /* touch chip-select */

    MX_SPI2_Init();
    HAL_NVIC_DisableIRQ(SPI2_IRQn);    /* blocking SPI only */
    boot_stage = 3;
    MX_FSMC_Init();
    boot_stage = 4;
    HAL_Delay(50);
    ILI9341_Init();
    ILI9341_FillRectangle(0, 0, 240, 320, 0xF800);
    ILI9341_FillRectangle(0, 0, 240, 12, 0x001F);
    touch_ui_run();
}

/* ---- fault / error paths: gate OFF first, then stop ------------------- */

static void __attribute__((noreturn)) fault_trap(void)
{
    __disable_irq();                   /* TIM2 ISR must not raise PA5 again */
    Gate_ForceOff();
    for (;;) {}                        /* IWDG (if running) resets the MCU   */
}

void NMI_Handler(void)        { fault_trap(); }
void HardFault_Handler(void)  { fault_trap(); }
void MemManage_Handler(void)  { fault_trap(); }
void BusFault_Handler(void)   { fault_trap(); }
void UsageFault_Handler(void) { fault_trap(); }

void Error_Handler(void)
{
    boot_error = boot_stage;
    safe_state();
    fault_trap();
}

void SysTick_Handler(void)
{
    HAL_IncTick();
}
