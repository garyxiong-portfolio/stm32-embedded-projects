/*
 * STM32 vineyard reservoir controller.
 *
 * Copyright (c) 2026 STMicroelectronics.
 * All rights reserved.
 *
 * This software is licensed under terms that can be found in the LICENSE file
 * in the root directory of this software component.
 * If no LICENSE file comes with this software, it is provided AS-IS.
 */

#include "stm32f4xx_hal.h"

#include <stdbool.h>
#include <stdint.h>
#include <stdarg.h>
#include <stdio.h>
#include <string.h>

typedef enum {
    PIPE_NONE, PIPE_ZONE_1, PIPE_ZONE_2, PIPE_ZONE_3, PIPE_INLET
} Pipeline;

typedef enum {
    DEPTH_PENDING, DEPTH_READING, DEPTH_NO_ECHO
} DepthResult;

/* Measure from the HC-SR04 face to the target at each end of its travel. */
#define FULL_DISTANCE_CM         5U
#define EMPTY_DISTANCE_CM       30U
#define FILL_COMPLETE_PERCENT   90U
#define FILL_CONFIRM_READINGS    3U
#define EMPTY_CONFIRM_READINGS   3U

/* Rising edges per motor-shaft revolution, measured at the encoder. */
#define ENCODER_PULSES_PER_REV  20U

/* Pulse widths align the distributor with each pipe in a 20 ms servo frame. */
#define SERVO_INLET_US        2200U
#define SERVO_ZONE_1_US        800U
#define SERVO_ZONE_2_US       1200U
#define SERVO_ZONE_3_US       1700U
#define SERVO_SETTLE_MS        400U

#if FULL_DISTANCE_CM < 2 || EMPTY_DISTANCE_CM > 400 || FULL_DISTANCE_CM >= EMPTY_DISTANCE_CM
#error "Choose full and empty distances within the HC-SR04 range (2 to 400 cm)."
#endif
#if ENCODER_PULSES_PER_REV == 0 || FILL_COMPLETE_PERCENT == 0 || FILL_COMPLETE_PERCENT > 99
#error "Check the encoder count and fill threshold."
#endif
#if FILL_CONFIRM_READINGS < 1 || FILL_CONFIRM_READINGS > 255
#error "Fill confirmation must use 1 to 255 readings."
#endif
#if EMPTY_CONFIRM_READINGS < 1 || EMPTY_CONFIRM_READINGS > 255
#error "Empty confirmation must use 1 to 255 readings."
#endif

#define B1_Pin GPIO_PIN_13
#define B1_GPIO_Port GPIOC
#define USART_TX_Pin GPIO_PIN_2
#define USART_TX_GPIO_Port GPIOA
#define USART_RX_Pin GPIO_PIN_3
#define USART_RX_GPIO_Port GPIOA
#define LD2_Pin GPIO_PIN_5
#define LD2_GPIO_Port GPIOA
#define RPM_Tick_Pin GPIO_PIN_2
#define RPM_Tick_GPIO_Port GPIOB
#define RPM_Tick_EXTI_IRQn EXTI2_IRQn
#define TMS_Pin GPIO_PIN_13
#define TMS_GPIO_Port GPIOA
#define TCK_Pin GPIO_PIN_14
#define TCK_GPIO_Port GPIOA
#define SWO_Pin GPIO_PIN_3
#define SWO_GPIO_Port GPIOB

#define HCSR04_Pin GPIO_PIN_8
#define HCSR04_GPIO_Port GPIOB
#define BLU_Pin GPIO_PIN_8
#define BLU_GPIO_Port GPIOA
#define GRN_Pin GPIO_PIN_11
#define GRN_GPIO_Port GPIOA
#define RED_Pin GPIO_PIN_12
#define RED_GPIO_Port GPIOA
#define DIGIT_B0_Pin GPIO_PIN_0
#define DIGIT_B0_GPIO_Port GPIOC
#define DIGIT_B1_Pin GPIO_PIN_1
#define DIGIT_B1_GPIO_Port GPIOC
#define DIGIT_B2_Pin GPIO_PIN_2
#define DIGIT_B2_GPIO_Port GPIOC
#define DIGIT_B3_Pin GPIO_PIN_3
#define DIGIT_B3_GPIO_Port GPIOC
#define DIGIT_A0_Pin GPIO_PIN_12
#define DIGIT_A0_GPIO_Port GPIOB
#define DIGIT_A1_Pin GPIO_PIN_13
#define DIGIT_A1_GPIO_Port GPIOB
#define DIGIT_A2_Pin GPIO_PIN_14
#define DIGIT_A2_GPIO_Port GPIOB
#define DIGIT_A3_Pin GPIO_PIN_15
#define DIGIT_A3_GPIO_Port GPIOB

ADC_HandleTypeDef hadc1;
TIM_HandleTypeDef htim2;
TIM_HandleTypeDef htim3;
TIM_HandleTypeDef htim4;
TIM_HandleTypeDef htim5;

UART_HandleTypeDef huart2;

void SystemClock_Config(void);
static void MX_GPIO_Init(void);
static void MX_USART2_UART_Init(void);
static void MX_ADC1_Init(void);
static void MX_TIM2_Init(void);
static void MX_TIM3_Init(void);
static void MX_TIM4_Init(void);
static void MX_TIM5_Init(void);

void Error_Handler(void);
void HAL_TIM_MspPostInit(TIM_HandleTypeDef *htim);
void Reservoir_Setup(void);
void Reservoir_Poll(void);

void Board_Init(void);
void Board_Write(const char *text);
char Board_ReadChar(void);
bool Board_ButtonPressed(void);
void Board_ModeLed(bool on);
void Board_AlarmLight(bool on);
void Board_SelectPipe(Pipeline pipe);
void Board_Motor(Pipeline pipe, uint8_t duty_percent);
uint8_t Board_ManualDuty(void);
DepthResult Board_ReadDepth(uint32_t now_ms, uint8_t *percent, bool allow_trigger);
void Board_DisplayDepth(uint8_t percent);

void Board_StartDay(void);
void Board_StopDay(void);
uint16_t Board_ScaledMinutes(void);
uint32_t Board_Millis(void);
uint32_t Board_EncoderTicks(void);

int main(void)
{
  HAL_Init();

  SystemClock_Config();

  MX_GPIO_Init();
  MX_USART2_UART_Init();
  MX_ADC1_Init();
  MX_TIM2_Init();
  MX_TIM3_Init();
  MX_TIM4_Init();
  MX_TIM5_Init();

  Reservoir_Setup();

  while (1)
  {
    Reservoir_Poll();
    __WFI();
  }
}

void SystemClock_Config(void)
{
  RCC_OscInitTypeDef RCC_OscInitStruct = {0};
  RCC_ClkInitTypeDef RCC_ClkInitStruct = {0};

  __HAL_RCC_PWR_CLK_ENABLE();
  __HAL_PWR_VOLTAGESCALING_CONFIG(PWR_REGULATOR_VOLTAGE_SCALE2);

  RCC_OscInitStruct.OscillatorType = RCC_OSCILLATORTYPE_HSI;
  RCC_OscInitStruct.HSIState = RCC_HSI_ON;
  RCC_OscInitStruct.HSICalibrationValue = RCC_HSICALIBRATION_DEFAULT;
  RCC_OscInitStruct.PLL.PLLState = RCC_PLL_NONE;

  if (HAL_RCC_OscConfig(&RCC_OscInitStruct) != HAL_OK)
  {
    Error_Handler();
  }

  RCC_ClkInitStruct.ClockType = RCC_CLOCKTYPE_HCLK | RCC_CLOCKTYPE_SYSCLK
                             | RCC_CLOCKTYPE_PCLK1 | RCC_CLOCKTYPE_PCLK2;
  RCC_ClkInitStruct.SYSCLKSource = RCC_SYSCLKSOURCE_HSI;
  RCC_ClkInitStruct.AHBCLKDivider = RCC_SYSCLK_DIV1;
  RCC_ClkInitStruct.APB1CLKDivider = RCC_HCLK_DIV1;
  RCC_ClkInitStruct.APB2CLKDivider = RCC_HCLK_DIV1;

  if (HAL_RCC_ClockConfig(&RCC_ClkInitStruct, FLASH_LATENCY_0) != HAL_OK)
  {
    Error_Handler();
  }
}

static void MX_ADC1_Init(void)
{
  ADC_ChannelConfTypeDef sConfig = {0};

  hadc1.Instance = ADC1;
  hadc1.Init.ClockPrescaler = ADC_CLOCK_SYNC_PCLK_DIV2;
  hadc1.Init.Resolution = ADC_RESOLUTION_8B;
  hadc1.Init.ScanConvMode = ENABLE;
  hadc1.Init.ContinuousConvMode = DISABLE;
  hadc1.Init.DiscontinuousConvMode = DISABLE;
  hadc1.Init.ExternalTrigConvEdge = ADC_EXTERNALTRIGCONVEDGE_NONE;
  hadc1.Init.ExternalTrigConv = ADC_SOFTWARE_START;
  hadc1.Init.DataAlign = ADC_DATAALIGN_RIGHT;
  hadc1.Init.NbrOfConversion = 1;
  hadc1.Init.DMAContinuousRequests = DISABLE;
  hadc1.Init.EOCSelection = ADC_EOC_SINGLE_CONV;
  if (HAL_ADC_Init(&hadc1) != HAL_OK)
  {
    Error_Handler();
  }

  sConfig.Channel = ADC_CHANNEL_9;
  sConfig.Rank = 1;
  sConfig.SamplingTime = ADC_SAMPLETIME_3CYCLES;
  if (HAL_ADC_ConfigChannel(&hadc1, &sConfig) != HAL_OK)
  {
    Error_Handler();
  }
}

/* TIM2 CH1 drives the distributor servo in a 20 ms frame. */
static void MX_TIM2_Init(void)
{
  TIM_ClockConfigTypeDef sClockSourceConfig = {0};
  TIM_MasterConfigTypeDef sMasterConfig = {0};
  TIM_OC_InitTypeDef sConfigOC = {0};

  htim2.Instance = TIM2;
  htim2.Init.Prescaler = 16-1;
  htim2.Init.CounterMode = TIM_COUNTERMODE_UP;
  htim2.Init.Period = 20000-1;
  htim2.Init.ClockDivision = TIM_CLOCKDIVISION_DIV1;
  htim2.Init.AutoReloadPreload = TIM_AUTORELOAD_PRELOAD_ENABLE;
  if (HAL_TIM_Base_Init(&htim2) != HAL_OK)
  {
    Error_Handler();
  }
  sClockSourceConfig.ClockSource = TIM_CLOCKSOURCE_INTERNAL;
  if (HAL_TIM_ConfigClockSource(&htim2, &sClockSourceConfig) != HAL_OK)
  {
    Error_Handler();
  }
  if (HAL_TIM_PWM_Init(&htim2) != HAL_OK)
  {
    Error_Handler();
  }
  sMasterConfig.MasterOutputTrigger = TIM_TRGO_RESET;
  sMasterConfig.MasterSlaveMode = TIM_MASTERSLAVEMODE_DISABLE;
  if (HAL_TIMEx_MasterConfigSynchronization(&htim2, &sMasterConfig) != HAL_OK)
  {
    Error_Handler();
  }
  sConfigOC.OCMode = TIM_OCMODE_PWM1;
  sConfigOC.Pulse = 0;
  sConfigOC.OCPolarity = TIM_OCPOLARITY_HIGH;
  sConfigOC.OCFastMode = TIM_OCFAST_DISABLE;
  if (HAL_TIM_PWM_ConfigChannel(&htim2, &sConfigOC, TIM_CHANNEL_1) != HAL_OK)
  {
    Error_Handler();
  }

  HAL_TIM_MspPostInit(&htim2);
}

/* TIM3 CH1 timestamps the HC-SR04 echo in microseconds. */
static void MX_TIM3_Init(void)
{
  TIM_ClockConfigTypeDef sClockSourceConfig = {0};
  TIM_MasterConfigTypeDef sMasterConfig = {0};
  TIM_IC_InitTypeDef sConfigIC = {0};

  htim3.Instance = TIM3;
  htim3.Init.Prescaler = 16-1;
  htim3.Init.CounterMode = TIM_COUNTERMODE_UP;
  htim3.Init.Period = 65536-1;
  htim3.Init.ClockDivision = TIM_CLOCKDIVISION_DIV1;
  htim3.Init.AutoReloadPreload = TIM_AUTORELOAD_PRELOAD_DISABLE;
  if (HAL_TIM_Base_Init(&htim3) != HAL_OK)
  {
    Error_Handler();
  }
  sClockSourceConfig.ClockSource = TIM_CLOCKSOURCE_INTERNAL;
  if (HAL_TIM_ConfigClockSource(&htim3, &sClockSourceConfig) != HAL_OK)
  {
    Error_Handler();
  }
  if (HAL_TIM_IC_Init(&htim3) != HAL_OK)
  {
    Error_Handler();
  }
  sMasterConfig.MasterOutputTrigger = TIM_TRGO_RESET;
  sMasterConfig.MasterSlaveMode = TIM_MASTERSLAVEMODE_DISABLE;
  if (HAL_TIMEx_MasterConfigSynchronization(&htim3, &sMasterConfig) != HAL_OK)
  {
    Error_Handler();
  }
  sConfigIC.ICPolarity = TIM_INPUTCHANNELPOLARITY_RISING;
  sConfigIC.ICSelection = TIM_ICSELECTION_DIRECTTI;
  sConfigIC.ICPrescaler = TIM_ICPSC_DIV1;
  sConfigIC.ICFilter = 0;
  if (HAL_TIM_IC_ConfigChannel(&htim3, &sConfigIC, TIM_CHANNEL_1) != HAL_OK)
  {
    Error_Handler();
  }
}

/* TIM4 CH1 and CH2 drive the two L9110 inputs at 500 Hz. */
static void MX_TIM4_Init(void)
{
  TIM_ClockConfigTypeDef sClockSourceConfig = {0};
  TIM_MasterConfigTypeDef sMasterConfig = {0};
  TIM_OC_InitTypeDef sConfigOC = {0};

  htim4.Instance = TIM4;
  htim4.Init.Prescaler = 16 - 1;
  htim4.Init.CounterMode = TIM_COUNTERMODE_UP;
  htim4.Init.Period = 2000 - 1;
  htim4.Init.ClockDivision = TIM_CLOCKDIVISION_DIV1;
  htim4.Init.AutoReloadPreload = TIM_AUTORELOAD_PRELOAD_ENABLE;

  if (HAL_TIM_Base_Init(&htim4) != HAL_OK)
  {
    Error_Handler();
  }

  sClockSourceConfig.ClockSource = TIM_CLOCKSOURCE_INTERNAL;
  if (HAL_TIM_ConfigClockSource(&htim4, &sClockSourceConfig) != HAL_OK)
  {
    Error_Handler();
  }

  if (HAL_TIM_PWM_Init(&htim4) != HAL_OK)
  {
    Error_Handler();
  }

  sMasterConfig.MasterOutputTrigger = TIM_TRGO_RESET;
  sMasterConfig.MasterSlaveMode = TIM_MASTERSLAVEMODE_DISABLE;

  if (HAL_TIMEx_MasterConfigSynchronization(&htim4, &sMasterConfig) != HAL_OK)
  {
    Error_Handler();
  }

  sConfigOC.OCMode = TIM_OCMODE_PWM1;
  sConfigOC.Pulse = 0;
  sConfigOC.OCPolarity = TIM_OCPOLARITY_HIGH;
  sConfigOC.OCFastMode = TIM_OCFAST_DISABLE;

  if (HAL_TIM_PWM_ConfigChannel(&htim4, &sConfigOC, TIM_CHANNEL_1) != HAL_OK)
  {
    Error_Handler();
  }

  sConfigOC.Pulse = 0;
  if (HAL_TIM_PWM_ConfigChannel(&htim4, &sConfigOC, TIM_CHANNEL_2) != HAL_OK)
  {
    Error_Handler();
  }

  HAL_TIM_MspPostInit(&htim4);
}

/* TIM5 advances the wall clock by one minute every 200 ms. */
static void MX_TIM5_Init(void)
{
  TIM_ClockConfigTypeDef sClockSourceConfig = {0};
  TIM_MasterConfigTypeDef sMasterConfig = {0};

  htim5.Instance = TIM5;
  htim5.Init.Prescaler = 16000-1;
  htim5.Init.CounterMode = TIM_COUNTERMODE_UP;
  htim5.Init.Period = 200-1;
  htim5.Init.ClockDivision = TIM_CLOCKDIVISION_DIV1;
  htim5.Init.AutoReloadPreload = TIM_AUTORELOAD_PRELOAD_ENABLE;

  if (HAL_TIM_Base_Init(&htim5) != HAL_OK)
  {
    Error_Handler();
  }

  sClockSourceConfig.ClockSource = TIM_CLOCKSOURCE_INTERNAL;

  if (HAL_TIM_ConfigClockSource(&htim5,
                               &sClockSourceConfig) != HAL_OK)
  {
    Error_Handler();
  }

  sMasterConfig.MasterOutputTrigger = TIM_TRGO_RESET;
  sMasterConfig.MasterSlaveMode = TIM_MASTERSLAVEMODE_DISABLE;

  if (HAL_TIMEx_MasterConfigSynchronization(
          &htim5, &sMasterConfig) != HAL_OK)
  {
    Error_Handler();
  }
}

static void MX_USART2_UART_Init(void)
{
  huart2.Instance = USART2;
  huart2.Init.BaudRate = 115200;
  huart2.Init.WordLength = UART_WORDLENGTH_8B;
  huart2.Init.StopBits = UART_STOPBITS_1;
  huart2.Init.Parity = UART_PARITY_NONE;
  huart2.Init.Mode = UART_MODE_TX_RX;
  huart2.Init.HwFlowCtl = UART_HWCONTROL_NONE;
  huart2.Init.OverSampling = UART_OVERSAMPLING_16;

  if (HAL_UART_Init(&huart2) != HAL_OK)
  {
    Error_Handler();
  }
}

static void MX_GPIO_Init(void)
{
  GPIO_InitTypeDef GPIO_InitStruct = {0};

  __HAL_RCC_GPIOC_CLK_ENABLE();
  __HAL_RCC_GPIOH_CLK_ENABLE();
  __HAL_RCC_GPIOA_CLK_ENABLE();
  __HAL_RCC_GPIOB_CLK_ENABLE();

  HAL_GPIO_WritePin(LD2_GPIO_Port, LD2_Pin, GPIO_PIN_RESET);

  GPIO_InitStruct.Pin = B1_Pin;
  GPIO_InitStruct.Mode = GPIO_MODE_INPUT;
  GPIO_InitStruct.Pull = GPIO_NOPULL;
  HAL_GPIO_Init(B1_GPIO_Port, &GPIO_InitStruct);

  GPIO_InitStruct.Pin = LD2_Pin;
  GPIO_InitStruct.Mode = GPIO_MODE_OUTPUT_PP;
  GPIO_InitStruct.Pull = GPIO_NOPULL;
  GPIO_InitStruct.Speed = GPIO_SPEED_FREQ_LOW;
  HAL_GPIO_Init(LD2_GPIO_Port, &GPIO_InitStruct);

  GPIO_InitStruct.Pin = RPM_Tick_Pin;
  GPIO_InitStruct.Mode = GPIO_MODE_IT_RISING;
  GPIO_InitStruct.Pull = GPIO_PULLUP;  /* The encoder has an open-collector output. */
  HAL_GPIO_Init(RPM_Tick_GPIO_Port, &GPIO_InitStruct);

  HAL_GPIO_WritePin(GPIOB, HCSR04_Pin | DIGIT_A0_Pin | DIGIT_A1_Pin | DIGIT_A2_Pin | DIGIT_A3_Pin, GPIO_PIN_RESET);
  GPIO_InitStruct.Pin = HCSR04_Pin | DIGIT_A0_Pin | DIGIT_A1_Pin | DIGIT_A2_Pin | DIGIT_A3_Pin;
  GPIO_InitStruct.Mode = GPIO_MODE_OUTPUT_PP;
  GPIO_InitStruct.Pull = GPIO_NOPULL;
  GPIO_InitStruct.Speed = GPIO_SPEED_FREQ_LOW;
  HAL_GPIO_Init(GPIOB, &GPIO_InitStruct);

  HAL_GPIO_WritePin(GPIOC, DIGIT_B0_Pin | DIGIT_B1_Pin | DIGIT_B2_Pin | DIGIT_B3_Pin, GPIO_PIN_RESET);
  GPIO_InitStruct.Pin = DIGIT_B0_Pin | DIGIT_B1_Pin | DIGIT_B2_Pin | DIGIT_B3_Pin;
  GPIO_InitStruct.Mode = GPIO_MODE_OUTPUT_PP;
  GPIO_InitStruct.Pull = GPIO_NOPULL;
  GPIO_InitStruct.Speed = GPIO_SPEED_FREQ_LOW;
  HAL_GPIO_Init(GPIOC, &GPIO_InitStruct);

  HAL_GPIO_WritePin(GPIOA, RED_Pin | GRN_Pin | BLU_Pin, GPIO_PIN_RESET);
  GPIO_InitStruct.Pin = RED_Pin | GRN_Pin | BLU_Pin;
  GPIO_InitStruct.Mode = GPIO_MODE_OUTPUT_PP;
  GPIO_InitStruct.Pull = GPIO_NOPULL;
  GPIO_InitStruct.Speed = GPIO_SPEED_FREQ_LOW;
  HAL_GPIO_Init(GPIOA, &GPIO_InitStruct);

  HAL_NVIC_SetPriority(EXTI2_IRQn, 0, 0);
  HAL_NVIC_EnableIRQ(EXTI2_IRQn);
}

#define PING_INTERVAL_MS 100U
#define ECHO_TIMEOUT_MS   35U
#define ECHO_US_PER_CM    58U

static volatile uint32_t encoder_ticks;
static volatile uint16_t scaled_minutes;

/* One producer in the UART IRQ, one consumer in the setup dialogue. */
static uint8_t rx_byte;
static volatile uint8_t rx_head, rx_tail;
static volatile char rx_queue[256];

typedef enum { ECHO_IDLE, ECHO_RISING, ECHO_FALLING, ECHO_READY } EchoState;
static volatile EchoState echo_state;
static uint16_t echo_rise_us;
static volatile uint16_t echo_width_us;
static uint32_t last_trigger_ms;

void Board_Init(void)
{
    if (HAL_TIM_PWM_Start(&htim4, TIM_CHANNEL_1) != HAL_OK ||
        HAL_TIM_PWM_Start(&htim4, TIM_CHANNEL_2) != HAL_OK ||
        HAL_TIM_PWM_Start(&htim2, TIM_CHANNEL_1) != HAL_OK ||
        HAL_TIM_IC_Start_IT(&htim3, TIM_CHANNEL_1) != HAL_OK ||
        HAL_UART_Receive_IT(&huart2, &rx_byte, 1) != HAL_OK) {
        Error_Handler();
    }
}

void Board_Write(const char *text)
{
    HAL_UART_Transmit(&huart2, (const uint8_t *)text, (uint16_t)strlen(text), 100);
}

char Board_ReadChar(void)
{
    while (rx_head == rx_tail) {
        __WFI();
    }
    char c = rx_queue[rx_tail];
    rx_tail++;
    return c;
}

void HAL_UART_RxCpltCallback(UART_HandleTypeDef *uart)
{
    if (uart->Instance == USART2) {
        uint8_t next = (uint8_t)(rx_head + 1U);
        if (next != rx_tail) {
            rx_queue[rx_head] = (char)rx_byte;
            rx_head = next;
        }
        HAL_UART_Receive_IT(uart, &rx_byte, 1);
    }
}

void HAL_UART_ErrorCallback(UART_HandleTypeDef *uart)
{
    if (uart->Instance == USART2 && uart->RxState == HAL_UART_STATE_READY) {
        HAL_UART_Receive_IT(uart, &rx_byte, 1);
    }
}

bool Board_ButtonPressed(void)
{
    return HAL_GPIO_ReadPin(B1_GPIO_Port, B1_Pin) == GPIO_PIN_RESET;
}

void Board_ModeLed(bool on)
{
    HAL_GPIO_WritePin(LD2_GPIO_Port, LD2_Pin, on ? GPIO_PIN_SET : GPIO_PIN_RESET);
}

static void set_rgb(uint16_t on_pins)
{
    const uint16_t rgb_pins = RED_Pin | GRN_Pin | BLU_Pin;
    uint16_t off_pins = rgb_pins & ~on_pins;
    GPIOA->BSRR = ((uint32_t)off_pins << 16) | on_pins;
}

void Board_AlarmLight(bool on)
{
    set_rgb(on ? RED_Pin | GRN_Pin | BLU_Pin : 0U);
}

void Board_SelectPipe(Pipeline pipe)
{
    static const struct {
        uint16_t servo_us;
        uint16_t led_pins;
    } outlets[] = {
        [PIPE_NONE]   = {0, 0},
        [PIPE_INLET]  = {SERVO_INLET_US, RED_Pin | BLU_Pin},
        [PIPE_ZONE_1] = {SERVO_ZONE_1_US, RED_Pin},
        [PIPE_ZONE_2] = {SERVO_ZONE_2_US, GRN_Pin},
        [PIPE_ZONE_3] = {SERVO_ZONE_3_US, BLU_Pin}
    };
    if (pipe != PIPE_NONE) {
        __HAL_TIM_SET_COMPARE(&htim2, TIM_CHANNEL_1, outlets[pipe].servo_us);
    }
    set_rgb(outlets[pipe].led_pins);
}

void Board_Motor(Pipeline pipe, uint8_t duty_percent)
{
    uint32_t period = __HAL_TIM_GET_AUTORELOAD(&htim4) + 1U;
    uint32_t pulse = period * duty_percent / 100U;
    if (pipe == PIPE_INLET) {
        __HAL_TIM_SET_COMPARE(&htim4, TIM_CHANNEL_2, 0);
        __HAL_TIM_SET_COMPARE(&htim4, TIM_CHANNEL_1, pulse);
    } else {
        __HAL_TIM_SET_COMPARE(&htim4, TIM_CHANNEL_1, 0);
        __HAL_TIM_SET_COMPARE(&htim4, TIM_CHANNEL_2, pipe == PIPE_NONE ? 0U : pulse);
    }
}

uint8_t Board_ManualDuty(void)
{
    uint32_t sample = 0;
    if (HAL_ADC_Start(&hadc1) == HAL_OK && HAL_ADC_PollForConversion(&hadc1, 2) == HAL_OK) {
        sample = HAL_ADC_GetValue(&hadc1);
    }
    HAL_ADC_Stop(&hadc1);
    return (uint8_t)((sample * 100U + 127U) / 255U);
}

static void display_digit(GPIO_TypeDef *port, const uint16_t pins[4], uint8_t digit)
{
    for (unsigned bit = 0; bit < 4; ++bit) {
        HAL_GPIO_WritePin(port, pins[bit], (digit & (1U << bit)) ? GPIO_PIN_SET : GPIO_PIN_RESET);
    }
}

void Board_DisplayDepth(uint8_t percent)
{
    static const uint16_t tens[] = {DIGIT_A0_Pin, DIGIT_A1_Pin, DIGIT_A2_Pin, DIGIT_A3_Pin};
    static const uint16_t ones[] = {DIGIT_B0_Pin, DIGIT_B1_Pin, DIGIT_B2_Pin, DIGIT_B3_Pin};
    display_digit(DIGIT_A0_GPIO_Port, tens, percent / 10U);
    display_digit(DIGIT_B0_GPIO_Port, ones, percent % 10U);
}

void HAL_TIM_IC_CaptureCallback(TIM_HandleTypeDef *timer)
{
    if (timer->Instance != TIM3 || timer->Channel != HAL_TIM_ACTIVE_CHANNEL_1) {
        return;
    }
    uint16_t capture = (uint16_t)HAL_TIM_ReadCapturedValue(timer, TIM_CHANNEL_1);
    if (echo_state == ECHO_RISING) {
        echo_rise_us = capture;
        __HAL_TIM_SET_CAPTUREPOLARITY(timer, TIM_CHANNEL_1, TIM_INPUTCHANNELPOLARITY_FALLING);
        echo_state = ECHO_FALLING;
    } else if (echo_state == ECHO_FALLING) {
        /* TIM3 wraps every 65536 us. A valid echo fits in one counter period. */
        echo_width_us = (uint16_t)(capture - echo_rise_us);
        echo_state = ECHO_READY;
    }
}

static void trigger_sonar(void)
{
    HAL_GPIO_WritePin(HCSR04_GPIO_Port, HCSR04_Pin, GPIO_PIN_SET);
    uint16_t start = (uint16_t)__HAL_TIM_GET_COUNTER(&htim3);
    while ((uint16_t)(__HAL_TIM_GET_COUNTER(&htim3) - start) < 12U) {}
    HAL_GPIO_WritePin(HCSR04_GPIO_Port, HCSR04_Pin, GPIO_PIN_RESET);
}

DepthResult Board_ReadDepth(uint32_t now_ms, uint8_t *percent, bool allow_trigger)
{
    DepthResult result = DEPTH_PENDING;
    uint16_t width = 0;
    bool trigger = false;
    uint32_t elapsed = now_ms - last_trigger_ms;

    /* Claim a completed capture or expire it before arming the next ping. */
    uint32_t irq_mask = __get_PRIMASK();
    __disable_irq();
    if (echo_state == ECHO_READY) {
        width = echo_width_us;
        result = DEPTH_READING;
        echo_state = ECHO_IDLE;
    } else if (echo_state != ECHO_IDLE && elapsed >= ECHO_TIMEOUT_MS) {
        result = DEPTH_NO_ECHO;
        echo_state = ECHO_IDLE;
    }
    if (allow_trigger && echo_state == ECHO_IDLE && elapsed >= PING_INTERVAL_MS) {
        __HAL_TIM_SET_CAPTUREPOLARITY(&htim3, TIM_CHANNEL_1, TIM_INPUTCHANNELPOLARITY_RISING);
        __HAL_TIM_CLEAR_FLAG(&htim3, TIM_FLAG_CC1 | TIM_FLAG_CC1OF);
        echo_state = ECHO_RISING;
        last_trigger_ms = now_ms;
        trigger = true;
    }
    __set_PRIMASK(irq_mask);
    if (trigger) {
        trigger_sonar();
    }
    if (result != DEPTH_READING) {
        return result;
    }
    if (width < 2U * ECHO_US_PER_CM || width > 400U * ECHO_US_PER_CM) {
        return DEPTH_NO_ECHO;
    }
    const unsigned full_echo_us = FULL_DISTANCE_CM * ECHO_US_PER_CM;
    const unsigned empty_echo_us = EMPTY_DISTANCE_CM * ECHO_US_PER_CM;
    if (width <= full_echo_us) {
        *percent = 99;
    } else if (width >= empty_echo_us) {
        *percent = 0;
    } else {
        unsigned span_us = empty_echo_us - full_echo_us;
        unsigned filled_us = empty_echo_us - width;
        /* Round up so a positive level cannot trigger the empty alarm. */
        *percent = (uint8_t)((filled_us * 99U + span_us - 1U) / span_us);
    }
    return DEPTH_READING;
}

void HAL_GPIO_EXTI_Callback(uint16_t pin)
{
    if (pin == RPM_Tick_Pin) {
        ++encoder_ticks;
    }
}

void HAL_TIM_PeriodElapsedCallback(TIM_HandleTypeDef *timer)
{
    if (timer->Instance == TIM5 && scaled_minutes < 24U * 60U) {
        ++scaled_minutes;
    }
}

void Board_StartDay(void)
{
    scaled_minutes = 0;
    last_trigger_ms = HAL_GetTick() - PING_INTERVAL_MS;
    __HAL_TIM_SET_COUNTER(&htim5, 0);
    __HAL_TIM_CLEAR_FLAG(&htim5, TIM_FLAG_UPDATE);
    if (HAL_TIM_Base_Start_IT(&htim5) != HAL_OK) {
        Error_Handler();
    }
}

void Board_StopDay(void)
{
    Board_Motor(PIPE_NONE, 0);
    HAL_TIM_Base_Stop_IT(&htim5);
    __HAL_TIM_SET_COMPARE(&htim2, TIM_CHANNEL_1, 0);
    Board_ModeLed(false);
    set_rgb(0);
}

uint16_t Board_ScaledMinutes(void) { return scaled_minutes; }
uint32_t Board_Millis(void)        { return HAL_GetTick(); }
uint32_t Board_EncoderTicks(void)  { return encoder_ticks; }

/* Reservoir control logic */
enum { PIPELINE_COUNT = 4, HOURS_PER_DAY = 24 };

typedef struct {
    Pipeline pipe;
    uint8_t option, start_hour, stop_hour;
} Slot;

typedef struct {
    uint8_t number;
    const Slot *operated;
    uint8_t last_duty;
    uint32_t start_ms, rpm_start_ms, rpm_start_ticks;
} Hour;

typedef enum { WAIT_FOR_B1, RUNNING, DAY_COMPLETE, EMPTY_ALARM } Mode;
static Mode mode;
static Slot schedule[PIPELINE_COUNT];  /* Inlet followed by the zones in entry order. */
static const Slot *selected;
static Hour hour;
static bool filled, depth_valid;
static uint8_t depth, manual_duty, full_readings, empty_readings;
static uint32_t selected_ms, last_adc_ms, mode_start_ms;

static enum { NEED_RELEASE, NEED_PRESS, NEED_FINAL_RELEASE } button_step;
static bool button_down;
static uint32_t button_changed_ms;

static const uint8_t pwm_percent[] = {0, 70, 85, 99};
static const char *const pipe_name[] = {
    [PIPE_NONE] = "", [PIPE_INLET] = "INLET",
    [PIPE_ZONE_1] = "ZONE 1", [PIPE_ZONE_2] = "ZONE 2", [PIPE_ZONE_3] = "ZONE 3"
};

static void print(const char *format, ...)
{
    char line[144];
    va_list args;
    va_start(args, format);
    vsnprintf(line, sizeof(line), format, args);
    va_end(args);
    Board_Write(line);
}

static int read_number(void)
{
    char input[2];
    size_t length = 0;
    for (;;) {
        char c = Board_ReadChar();
        if (c == '\r' || c == '\n') {
            if (length == 0) {
                continue;  /* Also skips the LF after a CRLF line ending. */
            }
            Board_Write("\r\n");
            break;
        }
        if (c == '\b' || c == 127) {
            if (length > 0) {
                --length;
                Board_Write("\b \b");
            }
        } else if (c >= ' ' && c <= '~') {
            if (length < sizeof(input)) {
                input[length] = c;
            }
            /* Count all typed characters so Backspace can undo an overlong entry. */
            ++length;
            char echo[] = {c, '\0'};
            Board_Write(echo);
        }
    }

    if (length > sizeof(input)) {
        return -1;
    }
    int value = 0;
    for (size_t i = 0; i < length; ++i) {
        if (input[i] < '0' || input[i] > '9') {
            return -1;
        }
        value = value * 10 + (input[i] - '0');
    }
    return value;
}

static uint8_t read_value(const char *label, int low, int high)
{
    for (;;) {
        print("%s (%d-%d)> ", label, low, high);
        int value = read_number();
        if (low <= value && value <= high) {
            return (uint8_t)value;
        }
        Board_Write("Invalid entry. Try again.\r\n");
    }
}

static uint8_t read_hour(const char *label, unsigned earliest, unsigned latest)
{
    for (;;) {
        unsigned value = read_value(label, 0, HOURS_PER_DAY - 1);
        if (value == 0 && latest == HOURS_PER_DAY) {
            return HOURS_PER_DAY;  /* Midnight at the end of the final window. */
        }
        if (earliest <= value && value <= latest) {
            return (uint8_t)value;
        }
        print("Use %02u:00-%02u:00.\r\n",
              earliest, latest);
    }
}

void Reservoir_Setup(void)
{
    Board_Init();
    Board_Motor(PIPE_NONE, 0);
    Board_ModeLed(false);
    Board_SelectPipe(PIPE_NONE);
    Board_DisplayDepth(0);
    Board_Write("\r\nSETUP MODE\r\n"
                "PWM: 0=Potentiometer, 1=70%, 2=85%, 3=99%\r\n");
    schedule[0].pipe = PIPE_INLET;
    schedule[0].option = read_value("Inlet PWM option", 0, 3);
    bool zone_used[PIPE_ZONE_3 + 1] = {false};
    char label[48];
    for (unsigned i = 1; i < PIPELINE_COUNT; ++i) {
        snprintf(label, sizeof(label), "Zone choice %u", i);
        unsigned zone;
        for (;;) {
            zone = read_value(label, PIPE_ZONE_1, PIPE_ZONE_3);
            if (!zone_used[zone]) {
                break;
            }
            Board_Write("Zone already selected.\r\n");
        }
        zone_used[zone] = true;
        schedule[i].pipe = (Pipeline)zone;
        snprintf(label, sizeof(label), "Zone %u PWM option", zone);
        schedule[i].option = read_value(label, 0, 3);
    }

    Board_Write("\r\nHours: 00-23, in order. Final stop 00 = 24:00.\r\n");
    unsigned earliest = 0;
    for (unsigned i = 0; i < PIPELINE_COUNT; ++i) {
        Slot *slot = &schedule[i];
        /* Leave one hour for each pipeline still to be scheduled. */
        unsigned remaining = PIPELINE_COUNT - 1U - i;
        unsigned latest_stop = HOURS_PER_DAY - remaining;
        snprintf(label, sizeof(label), "%s start hour", pipe_name[slot->pipe]);
        slot->start_hour = read_hour(label, earliest, latest_stop - 1U);
        snprintf(label, sizeof(label), "%s stop hour", pipe_name[slot->pipe]);
        slot->stop_hour = read_hour(label, slot->start_hour + 1U, latest_stop);
        earliest = slot->stop_hour;
    }

    Board_Write("\r\nSchedule\r\nPipeline | Start | Stop  | PWM option\r\n");
    for (unsigned i = 0; i < PIPELINE_COUNT; ++i) {
        const Slot *slot = &schedule[i];
        print("%-8s | %02u:00 | %02u:00 | ", pipe_name[slot->pipe],
              (unsigned)slot->start_hour, (unsigned)slot->stop_hour);
        if (slot->option == 0) {
            Board_Write("0 (potentiometer)\r\n");
        } else {
            print("%u (%u%%)\r\n", (unsigned)slot->option, (unsigned)pwm_percent[slot->option]);
        }
    }
    Board_Write("Press and release B1 to start.\r\n");
    mode = WAIT_FOR_B1;
    mode_start_ms = Board_Millis();
    button_down = Board_ButtonPressed();
    button_step = button_down ? NEED_RELEASE : NEED_PRESS;
    button_changed_ms = mode_start_ms;
}

static bool start_button_released(uint32_t now)
{
    bool down = Board_ButtonPressed();
    if (down != button_down) {
        button_down = down;
        button_changed_ms = now;
    }
    if (now - button_changed_ms < 25U) {
        return false;
    }
    if (button_step == NEED_RELEASE && !down) {
        button_step = NEED_PRESS;
    } else if (button_step == NEED_PRESS && down) {
        button_step = NEED_FINAL_RELEASE;
    } else if (button_step == NEED_FINAL_RELEASE && !down) {
        return true;
    }
    return false;
}

static const Slot *slot_for_hour(unsigned number)
{
    for (unsigned i = 0; i < PIPELINE_COUNT; ++i) {
        const Slot *slot = &schedule[i];
        if (slot->start_hour <= number && number < slot->stop_hour &&
            (slot->pipe == PIPE_INLET || filled)) {
            return slot;
        }
    }
    return NULL;
}

static void begin_hour(uint8_t number, uint32_t now, uint32_t ticks)
{
    hour = (Hour){.number = number, .start_ms = now, .rpm_start_ms = now, .rpm_start_ticks = ticks};
    const Slot *next = slot_for_hour(number);
    if (selected != next) {
        Board_Motor(PIPE_NONE, 0);
        selected = next;
        full_readings = 0;
        selected_ms = now;
        Board_SelectPipe(next ? next->pipe : PIPE_NONE);
    }
}

static void start_run(void)
{
    Board_Write("\r\nRUN MODE 00:00\r\n"
                "Hour  | Pipeline | PWM option | Motor RPM | Depth (%)\r\n");
    Board_ModeLed(true);
    Board_StartDay();
    mode = RUNNING;
    uint32_t now = Board_Millis();
    last_adc_ms = now - 50U;
    begin_hour(0, now, Board_EncoderTicks());
}

static void update_motor(uint32_t now)
{
    if (!selected || !depth_valid || (filled && depth == 0) ||
        (selected->pipe == PIPE_INLET && filled) ||
        now - selected_ms < SERVO_SETTLE_MS) {
        Board_Motor(PIPE_NONE, 0);
        return;
    }
    uint8_t duty = pwm_percent[selected->option];
    if (selected->option == 0) {
        if (now - last_adc_ms >= 50U) {
            manual_duty = Board_ManualDuty();
            last_adc_ms = now;
        }
        duty = manual_duty;
    }
    Board_Motor(selected->pipe, duty);
    if (duty != 0 || hour.operated != NULL) {
        hour.operated = selected;
        hour.last_duty = duty;
    }
}

static void report_hour(const Hour *past, uint32_t now, uint32_t ticks)
{
    uint32_t elapsed_ms = now - past->rpm_start_ms;
    uint32_t pulses = ticks - past->rpm_start_ticks;
    unsigned long rpm = 0;
    if (elapsed_ms != 0) {
        uint64_t divisor = (uint64_t)elapsed_ms * ENCODER_PULSES_PER_REV;
        rpm = (unsigned long)(((uint64_t)pulses * 60000U + divisor / 2U) / divisor);
    }
    const char *pipeline = "";
    char pwm[16] = "";
    if (past->operated != NULL) {
        pipeline = pipe_name[past->operated->pipe];
        snprintf(pwm, sizeof(pwm), "%u (%u%%)", (unsigned)past->operated->option,
                 (unsigned)past->last_duty);
    }
    /* Publish the same sample to both displays. Only an empty alarm updates them mid-hour. */
    Board_DisplayDepth(depth);
    print("%02u:00 | %-8s | %-10s | %9lu | %u%%%s\r\n",
          (unsigned)past->number, pipeline, pwm, rpm, (unsigned)depth,
          depth_valid ? "" : " (NO ECHO)");
}

static void poll_run(uint32_t now)
{
    uint8_t clock_hour = (uint8_t)(Board_ScaledMinutes() / 60U);
    uint32_t ticks = Board_EncoderTicks();
    /* Apply the last capture to the ending hour, including a capture waiting at midnight. */
    uint8_t measured_depth;
    DepthResult sample = Board_ReadDepth(now, &measured_depth, clock_hour < HOURS_PER_DAY);
    if (sample == DEPTH_NO_ECHO) {
        depth_valid = false;
        full_readings = 0;
        empty_readings = 0;
    } else if (sample == DEPTH_READING) {
        depth = measured_depth;
        depth_valid = true;
        if (filled && depth == 0) {
            /* Stop on the first empty reading and confirm before latching the alarm. */
            Board_Motor(PIPE_NONE, 0);
            if (++empty_readings >= EMPTY_CONFIRM_READINGS) {
                Board_StopDay();
                Board_DisplayDepth(0);
                mode = EMPTY_ALARM;
                mode_start_ms = now;
                Board_AlarmLight(true);
                if (clock_hour != hour.number) {
                    report_hour(&hour, now, ticks);
                }
                Board_Write("RESERVOIR IS EMPTY. Press RESET.\r\n");
                return;
            }
        } else {
            empty_readings = 0;
        }
        if (!filled && selected && selected->pipe == PIPE_INLET && depth >= FILL_COMPLETE_PERCENT) {
            if (++full_readings >= FILL_CONFIRM_READINGS) {
                filled = true;
                Board_Motor(PIPE_NONE, 0);
                Board_Write("Reservoir full. Inlet stopped.\r\n");
            }
        } else {
            full_readings = 0;
        }
    }

    if (clock_hour == HOURS_PER_DAY) {
        Board_StopDay();
        mode = DAY_COMPLETE;
        report_hour(&hour, now, ticks);
        Board_Write("24:00 Day complete. Press RESET.\r\n");
        return;
    }
    if (clock_hour != hour.number) {
        Hour past = hour;
        begin_hour(clock_hour, now, ticks);
        report_hour(&past, now, ticks);
        if (clock_hour == schedule[0].stop_hour && !filled) {
            Board_Write("Fill not confirmed. Zones disabled.\r\n");
        }
    }
    /* Start the RPM window after the first two real seconds of each 12 s hour. */
    if (now - hour.start_ms < 2000U) {
        hour.rpm_start_ms = now;
        hour.rpm_start_ticks = ticks;
    }
    update_motor(now);
}

void Reservoir_Poll(void)
{
    uint32_t now = Board_Millis();
    switch (mode) {
    case WAIT_FOR_B1:
        Board_ModeLed(((now - mode_start_ms) / 250U) % 2U == 0);
        if (start_button_released(now)) {
            start_run();
        }
        break;
    case RUNNING:
        poll_run(now);
        break;
    case EMPTY_ALARM:
        Board_AlarmLight(((now - mode_start_ms) / 250U) % 2U == 0);
        break;
    case DAY_COMPLETE:
        break;
    }
}

void HAL_MspInit(void)
{
  __HAL_RCC_SYSCFG_CLK_ENABLE();
  __HAL_RCC_PWR_CLK_ENABLE();
}

void HAL_TIM_Base_MspInit(TIM_HandleTypeDef* htim_base)
{
  GPIO_InitTypeDef GPIO_InitStruct = {0};
  if(htim_base->Instance==TIM2)
  {
    __HAL_RCC_TIM2_CLK_ENABLE();
  }
  else if(htim_base->Instance==TIM3)
  {
    __HAL_RCC_TIM3_CLK_ENABLE();

    __HAL_RCC_GPIOA_CLK_ENABLE();

    GPIO_InitStruct.Pin = GPIO_PIN_6;
    GPIO_InitStruct.Mode = GPIO_MODE_AF_PP;
    GPIO_InitStruct.Pull = GPIO_NOPULL;
    GPIO_InitStruct.Speed = GPIO_SPEED_FREQ_LOW;
    GPIO_InitStruct.Alternate = GPIO_AF2_TIM3;
    HAL_GPIO_Init(GPIOA, &GPIO_InitStruct);

    HAL_NVIC_SetPriority(TIM3_IRQn, 0, 0);
    HAL_NVIC_EnableIRQ(TIM3_IRQn);
  }
  else if(htim_base->Instance==TIM4)
  {
    __HAL_RCC_TIM4_CLK_ENABLE();
  }
  else if(htim_base->Instance==TIM5)
  {
    __HAL_RCC_TIM5_CLK_ENABLE();

    HAL_NVIC_SetPriority(TIM5_IRQn, 0, 0);
    HAL_NVIC_EnableIRQ(TIM5_IRQn);
  }
}

void HAL_TIM_MspPostInit(TIM_HandleTypeDef* htim)
{
  GPIO_InitTypeDef GPIO_InitStruct = {0};
  if(htim->Instance==TIM2)
  {
    __HAL_RCC_GPIOA_CLK_ENABLE();

    GPIO_InitStruct.Pin = GPIO_PIN_0;
    GPIO_InitStruct.Mode = GPIO_MODE_AF_PP;
    GPIO_InitStruct.Pull = GPIO_NOPULL;
    GPIO_InitStruct.Speed = GPIO_SPEED_FREQ_LOW;
    GPIO_InitStruct.Alternate = GPIO_AF1_TIM2;
    HAL_GPIO_Init(GPIOA, &GPIO_InitStruct);
  }
  else if(htim->Instance==TIM4)
  {
    __HAL_RCC_GPIOB_CLK_ENABLE();

    GPIO_InitStruct.Pin = GPIO_PIN_6|GPIO_PIN_7;
    GPIO_InitStruct.Mode = GPIO_MODE_AF_PP;
    GPIO_InitStruct.Pull = GPIO_NOPULL;
    GPIO_InitStruct.Speed = GPIO_SPEED_FREQ_LOW;
    GPIO_InitStruct.Alternate = GPIO_AF2_TIM4;
    HAL_GPIO_Init(GPIOB, &GPIO_InitStruct);
  }
}

void HAL_TIM_Base_MspDeInit(TIM_HandleTypeDef* htim_base)
{
  if(htim_base->Instance==TIM2)
  {
    __HAL_RCC_TIM2_CLK_DISABLE();
  }
  else if(htim_base->Instance==TIM3)
  {
    __HAL_RCC_TIM3_CLK_DISABLE();

    HAL_GPIO_DeInit(GPIOA, GPIO_PIN_6);

    HAL_NVIC_DisableIRQ(TIM3_IRQn);
  }
  else if(htim_base->Instance==TIM4)
  {
    __HAL_RCC_TIM4_CLK_DISABLE();
  }
  else if(htim_base->Instance==TIM5)
  {
    __HAL_RCC_TIM5_CLK_DISABLE();

    HAL_NVIC_DisableIRQ(TIM5_IRQn);
  }
}

void HAL_UART_MspInit(UART_HandleTypeDef* huart)
{
  GPIO_InitTypeDef GPIO_InitStruct = {0};
  if(huart->Instance==USART2)
  {
    __HAL_RCC_USART2_CLK_ENABLE();

    __HAL_RCC_GPIOA_CLK_ENABLE();

    GPIO_InitStruct.Pin = USART_TX_Pin|USART_RX_Pin;
    GPIO_InitStruct.Mode = GPIO_MODE_AF_PP;
    GPIO_InitStruct.Pull = GPIO_NOPULL;
    GPIO_InitStruct.Speed = GPIO_SPEED_FREQ_LOW;
    GPIO_InitStruct.Alternate = GPIO_AF7_USART2;
    HAL_GPIO_Init(GPIOA, &GPIO_InitStruct);

    HAL_NVIC_SetPriority(USART2_IRQn, 0, 0);
    HAL_NVIC_EnableIRQ(USART2_IRQn);
  }
}

void HAL_UART_MspDeInit(UART_HandleTypeDef* huart)
{
  if(huart->Instance==USART2)
  {
    __HAL_RCC_USART2_CLK_DISABLE();

    HAL_GPIO_DeInit(GPIOA, USART_TX_Pin|USART_RX_Pin);

    HAL_NVIC_DisableIRQ(USART2_IRQn);
  }
}

void HAL_ADC_MspInit(ADC_HandleTypeDef* hadc)
{
  GPIO_InitTypeDef GPIO_InitStruct = {0};
  if(hadc->Instance==ADC1)
  {
    __HAL_RCC_ADC1_CLK_ENABLE();

    __HAL_RCC_GPIOB_CLK_ENABLE();

    GPIO_InitStruct.Pin = GPIO_PIN_1;
    GPIO_InitStruct.Mode = GPIO_MODE_ANALOG;
    GPIO_InitStruct.Pull = GPIO_NOPULL;
    HAL_GPIO_Init(GPIOB, &GPIO_InitStruct);
  }
}

void HAL_ADC_MspDeInit(ADC_HandleTypeDef* hadc)
{
  if(hadc->Instance==ADC1)
  {
    __HAL_RCC_ADC1_CLK_DISABLE();

    HAL_GPIO_DeInit(GPIOB, GPIO_PIN_1);
  }
}

void NMI_Handler(void)
{
   while (1)
  {
  }
}

void HardFault_Handler(void)
{
  while (1)
  {
  }
}

void MemManage_Handler(void)
{
  while (1)
  {
  }
}

void BusFault_Handler(void)
{
  while (1)
  {
  }
}

void UsageFault_Handler(void)
{
  while (1)
  {
  }
}

void SVC_Handler(void)
{
}

void DebugMon_Handler(void)
{
}

void PendSV_Handler(void)
{
}

void SysTick_Handler(void)
{
  HAL_IncTick();
}

void EXTI2_IRQHandler(void)
{
  HAL_GPIO_EXTI_IRQHandler(RPM_Tick_Pin);
}

void TIM3_IRQHandler(void)
{
  HAL_TIM_IRQHandler(&htim3);
}

void TIM5_IRQHandler(void)
{
  HAL_TIM_IRQHandler(&htim5);
}

void USART2_IRQHandler(void)
{
  HAL_UART_IRQHandler(&huart2);
}

void Error_Handler(void)
{
  __disable_irq();
  if (__HAL_RCC_TIM4_IS_CLK_ENABLED())
  {
    TIM4->CCER &= ~(TIM_CCER_CC1E | TIM_CCER_CC2E);
    TIM4->CCR1 = 0;
    TIM4->CCR2 = 0;
  }
  while (1) {}
}

#ifdef USE_FULL_ASSERT

void assert_failed(uint8_t *file, uint32_t line)
{
}
#endif
