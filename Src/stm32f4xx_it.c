/* USER CODE BEGIN Header */
/**
  ******************************************************************************
  * @file    stm32f4xx_it.c
  * @brief   Interrupt service routines (reduced).
  *
  * The fault handlers (NMI/HardFault/MemManage/BusFault/UsageFault) and
  * SysTick_Handler are defined in main.c, because they must drive the triac
  * gate (PA5) low first.  The zero-cross, STOP, hall and TIM2 handlers live in
  * touch_ui.c.  Do not define any of them here again (multiple definition).
  ******************************************************************************
  */
/* USER CODE END Header */

#include "main.h"
#include "stm32f4xx_it.h"

void SVC_Handler(void) {}

void DebugMon_Handler(void) {}

void PendSV_Handler(void) {}
