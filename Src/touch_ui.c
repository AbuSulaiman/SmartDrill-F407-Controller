/* SmartDrill F407 - touch UI, zero-cross gate control, tach, safety.
 *
 * Fixes vs. the previous touch_ui.c:
 *  - TIM2 now really counts 1 us (PSC derived from the actual PCLK1; the old
 *    PSC=15 was only right for the 16 MHz HSI clock and gave 5.25 MHz at 168 MHz).
 *  - Hardware STOP (PC2) is a real EXTI2 interrupt now (the old handler was
 *    compiled out by a "TOACH_" typo and the IRQ was disabled).
 *  - PA5 is forced LOW at start, gate compare interrupts are disabled while
 *    the gate is disarmed (no wrap-around glitch every ~13 min).
 *  - TIM2->SR is cleared with "SR = ~flag" (the old "SR &= ~flag" is a
 *    read-modify-write race).
 *  - ZC noise filter, plausibility check of the measured mains period, no
 *    firing before a valid period is known.
 *  - Soft start: the motor always starts at 1 % and ramps up to the pot
 *    setting (SOFT_START_MS for 1 % -> 100 %); small dead-band at the bottom
 *    of the pot.
 *  - E03/E04 are suppressed until the motor has started normally (soft start
 *    finished + steady RPM, or ERR_MAX_WAIT_MS at the latest); E02 waits for the
 *    end of the soft start only.  E01/E05 stay immediate.
 *  - E03 lasting STALL_CUTOFF_MS switches the motor off (latched until START).
 *  - RPM display can be scaled to the spindle (HALL_TO_SPINDLE_RATIO_X100).
 *  - START held at power-up no longer starts the motor by itself.
 *  - ADC clock is PCLK2/4 = 21 MHz (was PCLK2/2 = 42 MHz, above the 36 MHz max).
 *  - RPM from the real time between hall edges (was 120 RPM resolution) and
 *    HALL_PULSES_PER_REV is configurable.
 *  - Touch needs 3 consistent samples before a button is accepted.
 *  - Independent watchdog (IWDG, ~1 s) fed from the main loop.
 *  - Removed the stray '%' in "ERR E01: EMERGENCY".
 *  - Version string is built from SMARTDRILL_FW_VERSION (one place only).
 *
 * Fixes 2026-12-15:
 *  - E03 never appeared with the hall signal missing: ramp_done_tick was reset
 *    by every +1 permille of pot noise, so startup_ok was never set.  It is now
 *    latched until the motor is switched off; pot setting has a 0.5 % hysteresis;
 *    ERR_MAX_WAIT_MS 5000 -> 2000.
 *  - ZC: noise edges < 7 ms are ignored without moving the reference; firing
 *    only after ZC_LOCK_COUNT consistent half-cycle periods (no firing at a wrong
 *    phase angle after a noise/missed edge, no bogus first period).
 *  - ZC lost for ZC_LOSS_MS while driven -> motor OFF, latched (E02) until START:
 *    no automatic full-power restart when the ZC signal returns.
 *  - TIM2 gate-ON check + set run with IRQs off (race with the STOP interrupt
 *    could leave PA5 HIGH).
 *  - HALL_MIN_PERIOD_US 200 -> 1000 (LM393 module, 2 magnets).
 *
 * Changes for the 50HA magnetic core drill (1400 W, spindle 0-750 RPM):
 *  - HALL_LOSS_MS 2500 -> 1000, STALL_CUTOFF_MS 3000 -> 500: a jammed spindle
 *    is switched off after ~1.5 s instead of ~5.5 s.
 *  - New jam detection: RPM < 30 % of the peak steady RPM for 2 x 500 ms -> OFF.
 *  - HALL_MIN_PERIOD_US -> 20000 (max 1500 RPM; stronger noise rejection).
 *  - Gate pulse fixed 600 us (was 250 us), clamped to end before the next ZC.
 */
#include "main.h"
#include "ili9341.h"
#include "touch_calibration.h"
#include <stdio.h>

#define SMARTDRILL_FW_VERSION "0.0"
#define SMARTDRILL_FW_TITLE   "SMARTDRILL OS  v" SMARTDRILL_FW_VERSION

/* ------------------------- configuration ------------------------------- */
#define TIMER_TICK_HZ            1000000UL  /* TIM2 tick = 1 us                      */
#define SOFT_START_MS            2000UL     /* 0 = disabled; time for 1 % -> 100 %   */
#define START_PERMILLE           10UL       /* motor always starts at 1 % and ramps up */
#define ERR_MAX_WAIT_MS          2000UL     /* E03/E04 wait for a steady RPM after the soft
                                             * start, but never longer than this           */
#define ZC_ERR_DELAY_MS          1000UL     /* E02 waits this long after the soft start    */
#define RPM_STABLE_PERCENT       15UL       /* two readings this close = steady RPM        */
#define STALL_CUTOFF_MS          500UL      /* E03 lasting this long switches the motor off
                                             * (1400 W motor: total cut-off ~1.5 s)        */
#define RPM_DROP_PERCENT         30UL       /* RPM below this % of the peak steady RPM ... */
#define RPM_DROP_WINDOWS         2u         /* ... for this many 500 ms windows = jam, OFF */
/* Hall-shaft revolutions per displayed revolution, x100.
 * 100 = hall sensor on the spindle; 1000 = hall on a motor shaft that turns
 * 10x per spindle turn (10:1 gearbox).  Set to your real ratio. */
#define HALL_TO_SPINDLE_RATIO_X100 100UL
#define SPEED_DEADBAND_PERMILLE  10UL       /* pot below 1 % = 0                     */
#define HALL_PULSES_PER_REV      2UL        /* hall pulses per motor revolution      */
#define HALL_MIN_PERIOD_US       20000UL    /* ignore hall edges closer than this (LM393
                                             * module has no hysteresis).  50HA spindle max
                                             * 750 RPM x 2 magnets = 40 ms; 20 ms = 1500 RPM */
/* The hall module is powered from 5 V and its output has its own pull-up, so the
 * MCU pull-up is OFF (no current from a 5 V signal into the 3.3 V supply). */
#define HALL_INPUT_PULL          GPIO_NOPULL
/* No hall edge for this long while the motor is driven = "no RPM" (E03).
 * Sensor on the spindle with TWO magnets: 1000 ms = 30 RPM. */
#define HALL_LOSS_MS             1000UL
/* Triac gate pulse: fixed length, long enough to latch the triac with the
 * inductive load of a 1400 W universal motor. */
#define GATE_PULSE_US            600UL
#define GATE_END_MARGIN_US       300UL      /* pulse must end this long before the next ZC */
/* Zero-cross: the detector gives one falling edge per HALF cycle (100 Hz at
 * 50 Hz mains, 120 Hz at 60 Hz).  Edges closer than ZC_MIN_PERIOD_US are noise
 * and are ignored completely (they do not move the timing reference). */
#define ZC_MIN_PERIOD_US         7000UL     /* 60 Hz half cycle = 8333 us            */
#define ZC_MAX_PERIOD_US         12000UL    /* 50 Hz half cycle = 10000 us           */
#define ZC_LOCK_COUNT            2u         /* consistent periods needed before firing */
#define ZC_LOSS_MS               100UL      /* no valid ZC for this long while driven
                                             * = motor OFF, latched until START (E02) */
#define POT_HYST_PERMILLE        5UL        /* ignore pot changes smaller than 0.5 % */
#define TOUCH_MAX_SPREAD         120u       /* raw counts between the 3 samples      */

/* colours */
#define C_BG        0x0000
#define C_PANEL     0x18E3
#define C_BORDER    0x4228
#define C_WHITE     0xFFFF
#define C_CYAN      0x07FF
#define C_GREEN     0x07E0
#define C_RED       0xF800
#define C_YELLOW    0xFFE0
#define C_ORANGE    0xFD20

extern uint16_t touch_read(uint8_t command);
extern volatile uint32_t touch_errors, boot_stage;
extern void Gate_ForceOff(void);

static const int px[5] = {20, 219, 20, 219, 120};
static const int py[5] = {20, 20, 299, 299, 160};
volatile uint16_t cal_raw_x[5], cal_raw_y[5];
volatile uint32_t cal_valid;
static float ax, bx, cx, ay, by, cy;

/* state shared with interrupt handlers */
static volatile uint32_t speed_percent;
static volatile uint32_t speed_permille;     /* pot setting (target)          */
static volatile uint32_t drive_permille;     /* soft-started value used by ISR */
static volatile uint32_t gate_allow;
static volatile uint32_t emergency_latched;
static volatile uint8_t  ui_running;

static volatile uint32_t hall_irq_edges;
static volatile uint32_t hall_last_cnt;
static volatile uint32_t last_hall_activity_tick;
static volatile uint32_t zc_irq_edges;
static volatile uint32_t zc_capture_period_us;
static volatile uint32_t zc_capture_last;
static volatile uint32_t zc_period_valid;
static volatile uint32_t zc_good_count;
static volatile uint32_t zc_ok_tick;         /* HAL tick of the last valid ZC edge */

/* main-loop only */
static uint32_t pot_value;
static uint32_t pot_filtered;
static uint32_t pot_fault;
static uint32_t hall_rate_hz, motor_rpm, zc_rate_hz;
static uint32_t sensor_disconnected = 0u;    /* reserved for E04 (not set by any test yet) */
static uint32_t ramp_done_tick;              /* 0 = soft start not finished yet */
static uint32_t startup_ok;                  /* motor started normally (enables E03/E04) */
static uint32_t stall_latched;               /* E03 cut-off happened; cleared by START   */
static volatile uint32_t zc_lost_latched;    /* ZC lost while driven; cleared by START   */
static uint32_t last_hw_start;
static uint32_t rpm_peak;                    /* highest steady RPM at the current pot setting */
static uint32_t rpm_peak_setting;            /* pot setting rpm_peak belongs to              */
static uint32_t rpm_drop_windows;

static uint32_t prev_speed   = 999u;
static uint32_t prev_rpm     = 999999u;
static uint32_t prev_hz      = 999999u;
static uint32_t prev_zc_hz   = 999999u;
static uint8_t  prev_running = 255u;
static uint32_t prev_err     = 999u;
static uint32_t prev_hw_s    = 99u;
static uint32_t prev_hw_t    = 99u;

/* --------------------------- watchdog ---------------------------------- */
static void iwdg_start(void)
{
    DBGMCU->APB1FZ |= DBGMCU_APB1_FZ_DBG_IWDG_STOP;   /* freeze while debugging */
    IWDG->KR  = 0xCCCCu;                              /* start (LSI on)         */
    IWDG->KR  = 0x5555u;                              /* unlock PR / RLR        */
    IWDG->PR  = 3u;                                   /* LSI / 32               */
    IWDG->RLR = 999u;                                 /* ~1 s (0.7 .. 1.9 s)    */
    uint32_t guard = 1000000u;
    while (IWDG->SR && --guard) {}
    IWDG->KR  = 0xAAAAu;
}

static inline void iwdg_feed(void)
{
    IWDG->KR = 0xAAAAu;
}

/* ----------------------- gate (PA5, active HIGH) ----------------------- */
/* Disarm: no compare interrupts, gate LOW, flags cleared.                  */
static inline void gate_disarm(void)
{
    TIM2->DIER &= ~(TIM_DIER_CC2IE | TIM_DIER_CC3IE);
    GPIOA->BSRR = (uint32_t)GPIO_PIN_5 << 16;
    TIM2->SR = ~(TIM_SR_CC2IF | TIM_SR_CC3IF);
}

static inline void gate_arm(uint32_t now, uint32_t delay_us, uint32_t pulse_us)
{
    TIM2->DIER &= ~(TIM_DIER_CC2IE | TIM_DIER_CC3IE);
    GPIOA->BSRR = (uint32_t)GPIO_PIN_5 << 16;
    TIM2->CCR2 = now + delay_us;
    TIM2->CCR3 = now + delay_us + pulse_us;
    TIM2->SR = ~(TIM_SR_CC2IF | TIM_SR_CC3IF);
    TIM2->DIER |= (TIM_DIER_CC2IE | TIM_DIER_CC3IE);
}

/* ------------------------------ init ----------------------------------- */
static void timer_init(void)
{
    __HAL_RCC_TIM2_CLK_ENABLE();

    uint32_t tclk = HAL_RCC_GetPCLK1Freq();
    if ((RCC->CFGR & RCC_CFGR_PPRE1) != RCC_CFGR_PPRE1_DIV1) tclk *= 2u;  /* timer clock = 2 x PCLK1 */

    TIM2->CR1   = 0u;
    TIM2->PSC   = (tclk / TIMER_TICK_HZ) - 1u;    /* 168 MHz core -> 84 MHz -> PSC 83 -> 1 MHz */
    TIM2->ARR   = 0xFFFFFFFFu;
    TIM2->CCR2  = 0u;
    TIM2->CCR3  = 0u;
    TIM2->DIER  = 0u;
    TIM2->EGR   = TIM_EGR_UG;
    TIM2->SR    = 0u;
    TIM2->CR1   = TIM_CR1_CEN;

    HAL_NVIC_SetPriority(TIM2_IRQn, 1u, 0u);
    HAL_NVIC_EnableIRQ(TIM2_IRQn);
}

static void inputs_init(void)
{
    __HAL_RCC_GPIOA_CLK_ENABLE();
    __HAL_RCC_GPIOB_CLK_ENABLE();
    __HAL_RCC_GPIOC_CLK_ENABLE();
    __HAL_RCC_SYSCFG_CLK_ENABLE();

    Gate_ForceOff();                    /* PA5 = output, LOW */
    timer_init();                       /* TIM2 must run before any EXTI can fire */

    GPIO_InitTypeDef g = {0};

    /* PA3: hall / tach, falling edge */
    g.Pin  = GPIO_PIN_3;
    g.Mode = GPIO_MODE_IT_FALLING;
    g.Pull = HALL_INPUT_PULL;
    HAL_GPIO_Init(GPIOA, &g);

    /* PA0: zero-cross detector, falling edge */
    g.Pin  = GPIO_PIN_0;
    g.Pull = GPIO_PULLUP;
    HAL_GPIO_Init(GPIOA, &g);

    /* PC2: hardware STOP, falling edge (active low) */
    g.Pin  = GPIO_PIN_2;
    HAL_GPIO_Init(GPIOC, &g);

    /* PB0: hardware START, PC5: touch pen IRQ (active low) */
    g.Mode = GPIO_MODE_INPUT;
    g.Pull = GPIO_PULLUP;
    g.Pin  = GPIO_PIN_0;
    HAL_GPIO_Init(GPIOB, &g);
    g.Pin  = GPIO_PIN_5;
    HAL_GPIO_Init(GPIOC, &g);

    __HAL_GPIO_EXTI_CLEAR_IT(GPIO_PIN_0 | GPIO_PIN_2 | GPIO_PIN_3);

    HAL_NVIC_SetPriority(EXTI2_IRQn, 0u, 0u);   /* STOP: highest  */
    HAL_NVIC_SetPriority(EXTI0_IRQn, 2u, 0u);   /* zero-cross     */
    HAL_NVIC_SetPriority(EXTI3_IRQn, 3u, 0u);   /* hall           */
    HAL_NVIC_EnableIRQ(EXTI2_IRQn);
    HAL_NVIC_EnableIRQ(EXTI0_IRQn);
    HAL_NVIC_EnableIRQ(EXTI3_IRQn);
}

/* ------------------------- interrupt handlers -------------------------- */
void EXTI3_IRQHandler(void)                      /* hall / tach */
{
    if (__HAL_GPIO_EXTI_GET_IT(GPIO_PIN_3) != RESET) {
        __HAL_GPIO_EXTI_CLEAR_IT(GPIO_PIN_3);
        uint32_t now = TIM2->CNT;
        if ((now - hall_last_cnt) >= HALL_MIN_PERIOD_US) {
            hall_last_cnt = now;
            hall_irq_edges++;
            last_hall_activity_tick = HAL_GetTick();
        }
    }
}

void EXTI2_IRQHandler(void)                      /* hardware STOP: immediate cut-off */
{
    if (__HAL_GPIO_EXTI_GET_IT(GPIO_PIN_2) != RESET) {
        __HAL_GPIO_EXTI_CLEAR_IT(GPIO_PIN_2);
        emergency_latched = 1u;
        ui_running = 0u;
        gate_allow = 0u;
        drive_permille = 0u;
        gate_disarm();
    }
}

void EXTI0_IRQHandler(void)                      /* mains zero-cross */
{
    if (__HAL_GPIO_EXTI_GET_IT(GPIO_PIN_0) == RESET) return;
    __HAL_GPIO_EXTI_CLEAR_IT(GPIO_PIN_0);

    uint32_t now = TIM2->CNT;
    uint32_t period = now - zc_capture_last;
    if (period < ZC_MIN_PERIOD_US) return;       /* noise: not a real zero-cross */
    zc_capture_last = now;
    zc_irq_edges++;

    /* Fire only after ZC_LOCK_COUNT consecutive periods that are inside the
     * mains window AND within 10 % of the previous one.  A noise edge (or a
     * missed edge) breaks the lock, the gate stays off until it is re-acquired:
     * no firing at a wrong phase angle. */
    uint32_t ok = 0u;
    if (period <= ZC_MAX_PERIOD_US) {
        uint32_t ref  = zc_capture_period_us;
        uint32_t diff = (period > ref) ? (period - ref) : (ref - period);
        if ((ref != 0u) && ((diff * 10u) <= ref)) {
            if (zc_good_count < ZC_LOCK_COUNT) zc_good_count++;
            ok = (zc_good_count >= ZC_LOCK_COUNT) ? 1u : 0u;
        } else {
            zc_good_count = 0u;
        }
        zc_capture_period_us = period;
    } else {
        zc_good_count = 0u;
        zc_capture_period_us = 0u;
    }
    zc_period_valid = ok;
    if (ok) zc_ok_tick = HAL_GetTick();

    if (gate_allow && (drive_permille > 0u) && zc_period_valid) {
        uint32_t half      = zc_capture_period_us;          /* us per half cycle */
        uint32_t min_delay = half / 10u;
        uint32_t max_delay = (half * 9u) / 10u;
        uint32_t pm        = (drive_permille > 1000u) ? 1000u : drive_permille;
        uint32_t delay_us  = max_delay - (((max_delay - min_delay) * pm) / 1000u);
        uint32_t pulse_us  = GATE_PULSE_US;
        if ((delay_us + pulse_us + GATE_END_MARGIN_US) > half) {
            pulse_us = (half > (delay_us + GATE_END_MARGIN_US)) ?
                       (half - delay_us - GATE_END_MARGIN_US) : 0u;
        }
        if (pulse_us < 100u) { gate_disarm(); return; }   /* too late in the half cycle */
        gate_arm(now, delay_us, pulse_us);
    } else {
        gate_disarm();
    }
}

void TIM2_IRQHandler(void)
{
    uint32_t sr = TIM2->SR;

    if (sr & TIM_SR_CC2IF) {                     /* delay elapsed: gate ON  */
        TIM2->SR = ~TIM_SR_CC2IF;
        /* Check and set must not be split by the STOP interrupt (EXTI2 has a
         * higher priority): otherwise STOP could disarm in between and PA5
         * would be set HIGH afterwards with no CC3 to switch it off. */
        uint32_t primask = __get_PRIMASK();
        __disable_irq();
        if (gate_allow && (drive_permille > 0u) && zc_period_valid) {
            GPIOA->BSRR = GPIO_PIN_5;
        }
        __set_PRIMASK(primask);
    }
    if (sr & TIM_SR_CC3IF) {                     /* pulse elapsed: gate OFF, disarm until next ZC */
        TIM2->SR = ~TIM_SR_CC3IF;
        GPIOA->BSRR = (uint32_t)GPIO_PIN_5 << 16;
        TIM2->DIER &= ~(TIM_DIER_CC2IE | TIM_DIER_CC3IE);
    }
}

/* ------------------------------- pot (ADC) ------------------------------ */
static void pot_init(void)
{
    __HAL_RCC_GPIOA_CLK_ENABLE();
    GPIO_InitTypeDef g = {0};
    g.Pin = GPIO_PIN_1; g.Mode = GPIO_MODE_ANALOG; g.Pull = GPIO_NOPULL;
    HAL_GPIO_Init(GPIOA, &g);

    __HAL_RCC_ADC1_CLK_ENABLE();
    ADC->CCR   = ADC_CCR_ADCPRE_0;     /* PCLK2 / 4 = 21 MHz (max 36 MHz)  */
    ADC1->CR1  = 0u;
    ADC1->CR2  = ADC_CR2_ADON;
    ADC1->SMPR2 = ADC_SMPR2_SMP1;      /* channel 1: 480 cycles            */
    ADC1->SQR1 = 0u;                   /* one conversion                   */
    ADC1->SQR3 = 1u;                   /* channel 1 = PA1                  */
    HAL_Delay(1);                      /* ADC wake-up time                 */
}

static uint32_t pot_read(void)
{
    ADC1->CR2 |= ADC_CR2_SWSTART;
    uint32_t guard = 50000u;
    while (!(ADC1->SR & ADC_SR_EOC) && --guard) {}
    return guard ? (ADC1->DR & 0xfffu) : 0xffffu;
}

static int pressed(void)
{
    return HAL_GPIO_ReadPin(GPIOC, GPIO_PIN_5) == GPIO_PIN_RESET;
}

/* ------------------------------ touch ---------------------------------- */
static int touch_sample(uint16_t *x, uint16_t *y)
{
    uint16_t xs[3], ys[3];
    uint32_t errors = touch_errors;

    (void)touch_read(0xD0);                      /* dummy conversion */
    for (int i = 0; i < 3; i++) {
        xs[i] = touch_read(0xD0);
        ys[i] = touch_read(0x90);
    }
    if ((touch_errors != errors) || !pressed()) return 0;

    uint16_t xmin = xs[0], xmax = xs[0], ymin = ys[0], ymax = ys[0];
    uint32_t sx = 0u, sy = 0u;
    for (int i = 0; i < 3; i++) {
        if (xs[i] < xmin) xmin = xs[i];
        if (xs[i] > xmax) xmax = xs[i];
        if (ys[i] < ymin) ymin = ys[i];
        if (ys[i] > ymax) ymax = ys[i];
        sx += xs[i];
        sy += ys[i];
    }
    if (((uint16_t)(xmax - xmin) > TOUCH_MAX_SPREAD) ||
        ((uint16_t)(ymax - ymin) > TOUCH_MAX_SPREAD)) return 0;

    *x = (uint16_t)(sx / 3u);
    *y = (uint16_t)(sy / 3u);
    return 1;
}

static float absf(float v) { return v < 0 ? -v : v; }

static int fit(void)
{
    float x0 = cal_raw_x[0], y0 = cal_raw_y[0];
    float dx1 = cal_raw_x[1]-x0, dy1 = cal_raw_y[1]-y0;
    float dx2 = cal_raw_x[2]-x0, dy2 = cal_raw_y[2]-y0;
    float det = dx1*dy2 - dx2*dy1;
    if (absf(det) < 1000000.0f) return 0;
    ax = 199.0f*dy2/det; bx = -199.0f*dx2/det;
    ay = -279.0f*dy1/det; by = 279.0f*dx1/det;
    cx = 20.0f-ax*x0-bx*y0; cy = 20.0f-ay*x0-by*y0;
    for (unsigned i = 3; i < 5; i++) {
        float x = ax*cal_raw_x[i]+bx*cal_raw_y[i]+cx;
        float y = ay*cal_raw_x[i]+by*cal_raw_y[i]+cy;
        if (absf(x-px[i]) > 15.0f || absf(y-py[i]) > 15.0f) return 0;
    }
    return 1;
}

/* True when no hall edge was seen for HALL_LOSS_MS.  Signed difference: an edge
 * that arrives after 'now' was sampled (negative difference) is not "lost". */
static uint32_t hall_lost(uint32_t now)
{
    int32_t d = (int32_t)(now - last_hall_activity_tick);
    return (d > (int32_t)HALL_LOSS_MS) ? 1u : 0u;
}

/* -------------------------------- UI ----------------------------------- */
static void draw_ui_layout(void)
{
    ILI9341_FillRectangle(0, 0, 240, 320, C_BG);
    ILI9341_FillRectangle(0, 0, 240, 26, C_PANEL);
    ILI9341_DrawString(18, 5, SMARTDRILL_FW_TITLE, C_CYAN, C_PANEL);

    ILI9341_FillRectangle(10, 34, 105, 50, C_GREEN);
    ILI9341_DrawString(38, 51, "START", C_BG, C_GREEN);

    ILI9341_FillRectangle(125, 34, 105, 50, C_RED);
    ILI9341_DrawString(158, 51, "STOP", C_WHITE, C_RED);

    ILI9341_FillRectangle(10, 92, 220, 56, C_PANEL);
    ILI9341_DrawString(18, 98, "SET SPEED:", C_WHITE, C_PANEL);
    ILI9341_FillRectangle(18, 122, 204, 16, C_BG);

    ILI9341_FillRectangle(10, 156, 220, 54, C_PANEL);
    ILI9341_DrawString(18, 164, "MOTOR RPM :", C_WHITE, C_PANEL);
    ILI9341_DrawString(18, 186, "HALL / AC :", C_WHITE, C_PANEL);

    ILI9341_FillRectangle(10, 218, 220, 26, C_PANEL);
    ILI9341_FillRectangle(10, 252, 220, 38, C_PANEL);
    ILI9341_DrawString(14, 298, "HW S:0 T:0", C_BORDER, C_BG);
}

static void update_ui_fast(uint32_t hw_start, uint32_t hw_stop, uint8_t force)
{
    char buf[32];

    if (force || speed_percent != prev_speed) {
        prev_speed = speed_percent;
        uint16_t color = C_GREEN;
        if (speed_percent > 80u) color = C_RED;
        else if (speed_percent > 50u) color = C_YELLOW;

        snprintf(buf, sizeof buf, "%3lu%%", (unsigned long)speed_percent);
        ILI9341_DrawString(155, 98, buf, color, C_PANEL);

        uint16_t fill = (uint16_t)((200u * speed_percent) / 100u);
        if (fill > 0u) ILI9341_FillRectangle(20, 124, fill, 12, color);
        if (fill < 200u) ILI9341_FillRectangle((uint16_t)(20u + fill), 124, (uint16_t)(200u - fill), 12, C_BG);
    }

    if (force || motor_rpm != prev_rpm) {
        prev_rpm = motor_rpm;
        snprintf(buf, sizeof buf, "%5lu RPM", (unsigned long)motor_rpm);
        ILI9341_DrawString(125, 164, buf, C_CYAN, C_PANEL);
    }

    if (force || hall_rate_hz != prev_hz || zc_rate_hz != prev_zc_hz) {
        prev_hz = hall_rate_hz;
        prev_zc_hz = zc_rate_hz;
        snprintf(buf, sizeof buf, "%3lu/%3luHz", (unsigned long)hall_rate_hz, (unsigned long)zc_rate_hz);
        ILI9341_DrawString(125, 186, buf, C_YELLOW, C_PANEL);
    }

    if (force || ui_running != prev_running) {
        prev_running = ui_running;
        if (ui_running) {
            ILI9341_FillRectangle(10, 218, 220, 26, C_GREEN);
            ILI9341_DrawString(55, 223, "STATE: RUNNING", C_BG, C_GREEN);
        } else {
            ILI9341_FillRectangle(10, 218, 220, 26, C_PANEL);
            ILI9341_DrawString(55, 223, "STATE: STOPPED", C_WHITE, C_PANEL);
        }
    }

    if (force || hw_start != prev_hw_s || hw_stop != prev_hw_t) {
        prev_hw_s = hw_start;
        prev_hw_t = hw_stop;
        snprintf(buf, sizeof buf, "HW S:%lu T:%lu", (unsigned long)hw_start, (unsigned long)hw_stop);
        ILI9341_DrawString(14, 298, buf, C_WHITE, C_BG);
    }

    uint32_t tick = HAL_GetTick();
    /* E03/E04 are only evaluated once the motor has started normally (soft start
     * finished and a steady RPM seen, or ERR_MAX_WAIT_MS passed). E02 only waits for
     * the end of the soft start. E01/E05/E03-cut-off are immediate. */
    uint32_t zc_check_active = (ramp_done_tick != 0u) && ((tick - ramp_done_tick) >= ZC_ERR_DELAY_MS);
    uint32_t err = 0u;

    if (emergency_latched) err = 1u;
    else if (pot_fault) err = 5u;
    else if (stall_latched) err = 6u;
    else if (zc_lost_latched) err = 7u;
    else if (startup_ok && sensor_disconnected) err = 4u;
    else if (zc_check_active && zc_rate_hz < 40u) err = 2u;
    else if (startup_ok && (speed_percent > 10u) &&
             hall_lost(tick)) err = 3u;

    if (force || err != prev_err) {
        prev_err = err;
        switch (err) {
            case 1u:
                ILI9341_FillRectangle(10, 252, 220, 38, C_RED);
                ILI9341_DrawString(24, 263, "ERR E01: EMERGENCY", C_WHITE, C_RED);
                break;
            case 2u:
                ILI9341_FillRectangle(10, 252, 220, 38, C_RED);
                ILI9341_DrawString(22, 263, "ERR E02: NO ZC SIGNAL", C_WHITE, C_RED);
                break;
            case 3u:
                ILI9341_FillRectangle(10, 252, 220, 38, C_ORANGE);
                ILI9341_DrawString(22, 263, "ERR E03: NO HALL RPM", C_BG, C_ORANGE);
                break;
            case 4u:
                ILI9341_FillRectangle(10, 252, 220, 38, C_ORANGE);
                ILI9341_DrawString(22, 263, "ERR E04: SENSOR OPEN", C_BG, C_ORANGE);
                break;
            case 5u:
                ILI9341_FillRectangle(10, 252, 220, 38, C_RED);
                ILI9341_DrawString(24, 263, "ERR E05: POT ADC ERR", C_WHITE, C_RED);
                break;
            case 6u:
                ILI9341_FillRectangle(10, 252, 220, 38, C_RED);
                ILI9341_DrawString(26, 263, "E03 STALL - MOTOR OFF", C_WHITE, C_RED);
                break;
            case 7u:
                ILI9341_FillRectangle(10, 252, 220, 38, C_RED);
                ILI9341_DrawString(22, 263, "E02 ZC LOST-MOTOR OFF", C_WHITE, C_RED);
                break;
            default:
                ILI9341_FillRectangle(10, 252, 220, 38, C_PANEL);
                ILI9341_DrawString(48, 263, "SYSTEM READY: OK", C_GREEN, C_PANEL);
                break;
        }
    }
}

/* ------------------------------ main loop ------------------------------ */
void touch_ui_run(void)
{
    boot_stage = 7;
    cal_raw_x[0] = TOUCH_TL_X; cal_raw_y[0] = TOUCH_TL_Y;
    cal_raw_x[1] = TOUCH_TR_X; cal_raw_y[1] = TOUCH_TR_Y;
    cal_raw_x[2] = TOUCH_BL_X; cal_raw_y[2] = TOUCH_BL_Y;
    cal_raw_x[3] = TOUCH_BR_X; cal_raw_y[3] = TOUCH_BR_Y;
    cal_raw_x[4] = TOUCH_CENTER_X; cal_raw_y[4] = TOUCH_CENTER_Y;
    cal_valid = (uint32_t)fit();

    Gate_ForceOff();

    if (!cal_valid) {
        ILI9341_FillRectangle(0, 0, 240, 320, C_BG);
        ILI9341_DrawString(20, 60, "CAL DATA ERROR", C_RED, C_BG);
        HAL_Delay(1000);               /* touch is disabled below; HW buttons still work */
    }

    pot_init();
    inputs_init();

    draw_ui_layout();
    update_ui_fast(0u, 0u, 1u);

    /* A START button already held at power-up must not start the motor. */
    last_hw_start = !HAL_GPIO_ReadPin(GPIOB, GPIO_PIN_0);

    boot_stage = 8;
    uint32_t ui_tick = 0;
    uint32_t rate_tick = HAL_GetTick();
    uint32_t ramp_tick = rate_tick;
    uint32_t hall_prev_total = 0u, hall_prev_last = 0u, zc_prev_total = 0u;
    uint8_t  hall_prev_ok = 0u;
    uint32_t rpm_prev = 0u, rpm_ok = 0u, e03_since = 0u;
    uint8_t  touch_lock = 0u;

    iwdg_start();

    for (;;) {
        iwdg_feed();
        uint32_t now = HAL_GetTick();

        uint32_t hw_start = !HAL_GPIO_ReadPin(GPIOB, GPIO_PIN_0);
        uint32_t hw_stop  = !HAL_GPIO_ReadPin(GPIOC, GPIO_PIN_2);

        if (hw_stop) {
            emergency_latched = 1u;
            ui_running = 0u;
        } else if (hw_start && !last_hw_start) {
            emergency_latched = 0u;
            stall_latched = 0u;
            zc_lost_latched = 0u;
            ui_running = 1u;
        }
        last_hw_start = hw_start;

        if (pressed()) {
            if (!touch_lock && cal_valid) {
                uint16_t x, y;
                if (touch_sample(&x, &y)) {
                    touch_lock = 1u;
                    int mx = (int)(ax * (float)x + bx * (float)y + cx + 0.5f);
                    int my = (int)(ay * (float)x + by * (float)y + cy + 0.5f);
                    if (my >= 30 && my <= 90) {
                        if (mx < 118 && !hw_stop) {
                            emergency_latched = 0u;
                            stall_latched = 0u;
                            zc_lost_latched = 0u;
                            ui_running = 1u;
                        } else if (mx >= 122) {
                            ui_running = 0u;
                        }
                    }
                }
            }
        } else {
            touch_lock = 0u;
        }

        /* ---- pot -> speed setting ---- */
        pot_value = pot_read();
        pot_fault = (pot_value > 4095u) ? 1u : 0u;
        if (pot_fault) {
            speed_percent = 0u;
            speed_permille = 0u;
            pot_filtered = 0u;
        } else {
            if (pot_filtered == 0u) pot_filtered = pot_value;
            else pot_filtered = (pot_filtered + pot_value) >> 1;

            uint32_t pm = (pot_filtered * 1000u + 2047u) / 4095u;
            if (pm > 1000u) pm = 1000u;
            if (pm < SPEED_DEADBAND_PERMILLE) pm = 0u;
            /* hysteresis: ADC noise of a few counts must not move the setting */
            uint32_t cur = speed_permille;
            if ((pm == 0u) || (pm == 1000u) ||
                (pm + POT_HYST_PERMILLE < cur) || (pm > cur + POT_HYST_PERMILLE)) {
                speed_permille = pm;
            }
            pm = speed_permille;

            uint32_t pc = (pm + 5u) / 10u;
            speed_percent = (pc > 100u) ? 100u : pc;
        }

        /* ---- soft start / gate permission ---- */
        uint32_t want_run = (ui_running && !hw_stop && !emergency_latched &&
                             !zc_lost_latched && !pot_fault && (speed_permille > 0u)) ? 1u : 0u;
        uint32_t new_drive = 0u;
        if (want_run) {
            new_drive = speed_permille;
#if SOFT_START_MS > 0
            if (drive_permille == 0u) {
                /* motor start: begin at START_PERMILLE (1 %) and ramp up */
                if (new_drive > START_PERMILLE) new_drive = START_PERMILLE;
                ramp_tick = now;
            } else if (new_drive > drive_permille) {
                uint32_t dt = now - ramp_tick;
                if (dt >= 10u) {
                    uint32_t step = (1000u * dt) / SOFT_START_MS;
                    if (step == 0u) step = 1u;
                    uint32_t next = drive_permille + step;
                    if (next < new_drive) new_drive = next;
                    ramp_tick = now;
                } else {
                    new_drive = drive_permille;      /* hold until next step */
                }
            }
#endif
        } else {
            ramp_tick = now;
        }

        /* Commit atomically and re-check the flags the STOP interrupt may have
         * changed since they were read above. */
        {
            uint32_t primask = __get_PRIMASK();
            __disable_irq();
            if (emergency_latched || !ui_running || (new_drive == 0u)) {
                drive_permille = 0u;
                gate_allow = 0u;
                gate_disarm();
            } else {
                drive_permille = new_drive;
                gate_allow = 1u;
            }
            __set_PRIMASK(primask);
        }

        /* Soft start finished = drive has reached the pot setting.  LATCHED until
         * the motor is switched off: before, every +1 permille of pot noise reset
         * it, so startup_ok was never set and E03 / the stall cut-off never came. */
        if (drive_permille == 0u) {
            ramp_done_tick = 0u;
        } else if ((ramp_done_tick == 0u) && (drive_permille >= speed_permille)) {
            ramp_done_tick = (now != 0u) ? now : 1u;
        }

        /* ---- ZC lost while driven: motor OFF, no automatic restart ---- */
        if ((drive_permille > 0u) &&
            ((int32_t)(now - zc_ok_tick) > (int32_t)ZC_LOSS_MS)) {
            zc_lost_latched = 1u;
            ui_running = 0u;               /* gate is switched off by the commit block next pass */
        }

        /* ---- rate / RPM every 500 ms ---- */
        if ((now - rate_tick) >= 500u) {
            uint32_t elapsed = now - rate_tick;

            uint32_t primask = __get_PRIMASK();
            __disable_irq();
            uint32_t hall_total = hall_irq_edges;
            uint32_t hall_last  = hall_last_cnt;
            uint32_t zc_total   = zc_irq_edges;
            __set_PRIMASK(primask);

            uint32_t n    = hall_total - hall_prev_total;
            uint32_t span = hall_last - hall_prev_last;      /* us covering exactly n intervals */

            if (n == 0u) {
                if (hall_lost(now)) {                        /* really stopped */
                    hall_rate_hz = 0u;
                    motor_rpm = 0u;
                    hall_prev_ok = 0u;
                }                                            /* else: slow shaft, keep last reading */
            } else if (hall_prev_ok && (span > 0u)) {
                hall_rate_hz = (uint32_t)(((uint64_t)n * 1000000ULL + span / 2u) / span);
                motor_rpm = (uint32_t)(((uint64_t)n * 6000000000ULL) /
                            ((uint64_t)span * HALL_PULSES_PER_REV * HALL_TO_SPINDLE_RATIO_X100));
            } else {                                         /* first window with edges */
                hall_rate_hz = (n * 1000u + elapsed / 2u) / elapsed;
                motor_rpm = (uint32_t)(((uint64_t)n * 6000000ULL) /
                            ((uint64_t)elapsed * HALL_PULSES_PER_REV * HALL_TO_SPINDLE_RATIO_X100));
            }
            if (n > 0u) hall_prev_ok = 1u;
            hall_prev_total = hall_total;
            hall_prev_last  = hall_last;

            zc_rate_hz = ((zc_total - zc_prev_total) * 1000u + elapsed / 2u) / elapsed;
            zc_prev_total = zc_total;

            /* Steady-RPM detection: two consecutive windows that lie entirely after
             * the soft start, both non-zero and within RPM_STABLE_PERCENT. */
            if ((ramp_done_tick != 0u) && ((int32_t)(rate_tick - ramp_done_tick) >= 0)) {
                if ((motor_rpm > 0u) && (rpm_prev > 0u)) {
                    uint32_t d = (motor_rpm > rpm_prev) ? (motor_rpm - rpm_prev) : (rpm_prev - motor_rpm);
                    if ((d * 100u) <= (rpm_prev * RPM_STABLE_PERCENT)) rpm_ok = 1u;
                }
                rpm_prev = motor_rpm;
            } else {
                rpm_prev = 0u;
            }

            /* Jam detection: RPM falls below RPM_DROP_PERCENT of the peak steady RPM
             * for RPM_DROP_WINDOWS windows -> motor OFF (latched, like E03 stall).
             * The reference is re-learned whenever the pot setting changes. */
            if (!startup_ok || !rpm_ok || (speed_permille != rpm_peak_setting)) {
                rpm_peak = 0u;
                rpm_drop_windows = 0u;
                rpm_peak_setting = speed_permille;
            } else {
                if (motor_rpm > rpm_peak) rpm_peak = motor_rpm;
                if ((rpm_peak > 0u) && ((motor_rpm * 100u) < (rpm_peak * RPM_DROP_PERCENT))) {
                    if (++rpm_drop_windows >= RPM_DROP_WINDOWS) {
                        stall_latched = 1u;
                        ui_running = 0u;   /* gate is switched off by the commit block next pass */
                    }
                } else {
                    rpm_drop_windows = 0u;
                }
            }

            rate_tick = now;
        }

        /* ---- motor started normally? (enables E03/E04) ---- */
        if (drive_permille == 0u) {
            startup_ok = 0u;
            rpm_ok = 0u;
        } else if (!startup_ok && (ramp_done_tick != 0u) &&
                   (rpm_ok || ((now - ramp_done_tick) >= ERR_MAX_WAIT_MS))) {
            startup_ok = 1u;
        }

        /* ---- no hall pulses while driven: switch off after STALL_CUTOFF_MS ---- */
        if (startup_ok && (speed_percent > 10u) && hall_lost(now)) {
            if (e03_since == 0u) {
                e03_since = now;
            } else if ((now - e03_since) >= STALL_CUTOFF_MS) {
                stall_latched = 1u;
                ui_running = 0u;           /* gate is switched off by the commit block next pass */
            }
        } else {
            e03_since = 0u;
        }

        if ((now - ui_tick) >= 40u) {
            ui_tick = now;
            update_ui_fast(hw_start, hw_stop, 0u);
        }
    }
}
