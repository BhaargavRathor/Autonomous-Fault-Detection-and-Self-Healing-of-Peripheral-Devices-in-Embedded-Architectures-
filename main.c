/* USER CODE BEGIN Header */
/**
  ******************************************************************************
  * @file           : main.c
  * @brief          : Main program body - Self-Healing Peripheral Monitoring System
  ******************************************************************************
  * @attention
  *
  * Copyright (c) 2026 STMicroelectronics.
  * All rights reserved.
  *
  * This software is licensed under terms that can be found in the LICENSE file
  * in the root directory of this software component.
  * If no LICENSE file comes with this software, it is provided AS-IS.
  *
  ******************************************************************************
  */
/* USER CODE END Header */

/* Includes ------------------------------------------------------------------*/
#include "main.h"
#include <stdio.h>
#include <string.h>

/* FIX 1: Removed duplicate OLED_ADDR definition.
   BMP_ADDR uses 8-bit shifted address for HAL. OLED_ADDR set once here. */
#define BMP_ADDR  (0x76 << 1)   // BMP280 I2C address (8-bit). Try (0x77 << 1) if needed.
#define OLED_ADDR (0x3C << 1)   // SSD1306 OLED I2C address = 0x78. Try 0x7A if not working.

#define OK   1
#define FAIL 0

/* Private includes ----------------------------------------------------------*/
/* USER CODE BEGIN Includes */

/* USER CODE END Includes */

/* Private typedef -----------------------------------------------------------*/
/* USER CODE BEGIN PTD */

/* USER CODE END PTD */

/* Private define ------------------------------------------------------------*/
/* USER CODE BEGIN PD */

/* ─── Push Button Pin Definitions ───────────────────────────────────────────
   PB12 = Trigger manual SENSOR_FAIL (active LOW — pull-up, pressed = GND)
   PB13 = Trigger manual RECOVERY    (active LOW — pull-up, pressed = GND)
   Both pins are already configured as GPIO_MODE_INPUT + GPIO_PULLUP
   in MX_GPIO_Init(). No hardware change needed. */
#define BTN_FAIL_PIN     GPIO_PIN_12
#define BTN_FAIL_PORT    GPIOB

#define BTN_RECOVER_PIN  GPIO_PIN_13
#define BTN_RECOVER_PORT GPIOB

/* Debounce hold time in milliseconds.
   Increase if you get false triggers from noisy buttons. */
#define BTN_DEBOUNCE_MS  50

/* USER CODE END PD */

/* Private macro -------------------------------------------------------------*/
/* USER CODE BEGIN PM */

/* USER CODE END PM */

/* Private variables ---------------------------------------------------------*/
I2C_HandleTypeDef hi2c1;
UART_HandleTypeDef huart1;

/* USER CODE BEGIN PV */

/* ─── Button Override Flag ───────────────────────────────────────────────────
   Set to 1 by PB12 press → forces SENSOR_FAIL state in the main loop,
   regardless of actual BMP280 status. Cleared back to 0 by PB13 press
   (triggers RECOVERING state, then returns to normal sensor polling). */
static uint8_t btn_fault_override = 0;

/* USER CODE END PV */

/* Private function prototypes -----------------------------------------------*/
void SystemClock_Config(void);
static void MX_GPIO_Init(void);
static void MX_I2C1_Init(void);
static void MX_USART1_UART_Init(void);

/* USER CODE BEGIN PFP */

/* USER CODE END PFP */

/* Private user code ---------------------------------------------------------*/
/* USER CODE BEGIN 0 */

/* ─── OLED (SSD1306) Driver ────────────────────────────────────────────────── */

void OLED_Command(uint8_t cmd)
{
    uint8_t data[2] = {0x00, cmd};   // 0x00 = control byte for command
    HAL_I2C_Master_Transmit(&hi2c1, OLED_ADDR, data, 2, 100);
}

void OLED_Data(uint8_t *data, uint16_t size)
{
    /* FIX 2: Increased temp buffer size from 129 to 255 to safely handle
       longer data bursts. Previously could overflow with strings > 25 chars. */
    uint8_t temp[255];
    temp[0] = 0x40;                  // 0x40 = control byte for data
    memcpy(&temp[1], data, size);
    HAL_I2C_Master_Transmit(&hi2c1, OLED_ADDR, temp, size + 1, 100);
}

void OLED_Init(void)
{
    HAL_Delay(100);                  // Let OLED power up before sending commands

    OLED_Command(0xAE);              // Display OFF
    OLED_Command(0x20); OLED_Command(0x10); // Memory mode: Page Addressing
    OLED_Command(0xB0);              // Set page start address = page 0
    OLED_Command(0xC8);              // COM scan direction: remapped (top to bottom)
    OLED_Command(0x00);              // Lower column start = 0
    OLED_Command(0x10);              // Higher column start = 0
    OLED_Command(0x40);              // Display start line = 0
    OLED_Command(0x81); OLED_Command(0xFF); // Max contrast
    OLED_Command(0xA1);              // Segment re-map: col 127 -> SEG0
    OLED_Command(0xA6);              // Normal display (not inverted)
    OLED_Command(0xA8); OLED_Command(0x3F); // Multiplex ratio = 64 (for 128x64)
    OLED_Command(0xA4);              // Output follows RAM
    OLED_Command(0xD3); OLED_Command(0x00); // Display offset = 0
    OLED_Command(0xD5); OLED_Command(0xF0); // Clock divide ratio / oscillator frequency
    OLED_Command(0xD9); OLED_Command(0x22); // Pre-charge period
    OLED_Command(0xDA); OLED_Command(0x12); // COM pins hardware config (alt, no remap)
    OLED_Command(0xDB); OLED_Command(0x20); // VCOMH deselect level
    OLED_Command(0x8D); OLED_Command(0x14); // Charge pump ON
    OLED_Command(0xAF);              // Display ON
}

void OLED_Clear(void)
{
    uint8_t buffer[128];
    memset(buffer, 0x00, sizeof(buffer));   // fill with zeros (all pixels off)

    for (int page = 0; page < 8; page++)
    {
        OLED_Command(0xB0 + page);   // Set page address
        OLED_Command(0x00);          // Lower column = 0
        OLED_Command(0x10);          // Higher column = 0
        OLED_Data(buffer, 128);      // Send 128 zero bytes to clear the row
    }
}

/* ─── Font Table ────────────────────────────────────────────────────────────
   FIX 3: Added a full 5x7 ASCII font (printable chars 0x20 to 0x7E).
   Each character = 5 bytes (columns), 1 byte per column, LSB = top pixel.
   Previously OLED_ShowString used a dummy {0x7F} pattern for every character,
   which rendered only vertical bars — now replaced with this proper font. */
static const uint8_t font5x7[][5] = {
    {0x00,0x00,0x00,0x00,0x00}, // ' ' (0x20) Space
    {0x00,0x00,0x5F,0x00,0x00}, // '!'
    {0x00,0x07,0x00,0x07,0x00}, // '"'
    {0x14,0x7F,0x14,0x7F,0x14}, // '#'
    {0x24,0x2A,0x7F,0x2A,0x12}, // '$'
    {0x23,0x13,0x08,0x64,0x62}, // '%'
    {0x36,0x49,0x55,0x22,0x50}, // '&'
    {0x00,0x05,0x03,0x00,0x00}, // '\''
    {0x00,0x1C,0x22,0x41,0x00}, // '('
    {0x00,0x41,0x22,0x1C,0x00}, // ')'
    {0x14,0x08,0x3E,0x08,0x14}, // '*'
    {0x08,0x08,0x3E,0x08,0x08}, // '+'
    {0x00,0x50,0x30,0x00,0x00}, // ','
    {0x08,0x08,0x08,0x08,0x08}, // '-'
    {0x00,0x60,0x60,0x00,0x00}, // '.'
    {0x20,0x10,0x08,0x04,0x02}, // '/'
    {0x3E,0x51,0x49,0x45,0x3E}, // '0'
    {0x00,0x42,0x7F,0x40,0x00}, // '1'
    {0x42,0x61,0x51,0x49,0x46}, // '2'
    {0x21,0x41,0x45,0x4B,0x31}, // '3'
    {0x18,0x14,0x12,0x7F,0x10}, // '4'
    {0x27,0x45,0x45,0x45,0x39}, // '5'
    {0x3C,0x4A,0x49,0x49,0x30}, // '6'
    {0x01,0x71,0x09,0x05,0x03}, // '7'
    {0x36,0x49,0x49,0x49,0x36}, // '8'
    {0x06,0x49,0x49,0x29,0x1E}, // '9'
    {0x00,0x36,0x36,0x00,0x00}, // ':'
    {0x00,0x56,0x36,0x00,0x00}, // ';'
    {0x08,0x14,0x22,0x41,0x00}, // '<'
    {0x14,0x14,0x14,0x14,0x14}, // '='
    {0x00,0x41,0x22,0x14,0x08}, // '>'
    {0x02,0x01,0x51,0x09,0x06}, // '?'
    {0x32,0x49,0x79,0x41,0x3E}, // '@'
    {0x7E,0x11,0x11,0x11,0x7E}, // 'A'
    {0x7F,0x49,0x49,0x49,0x36}, // 'B'
    {0x3E,0x41,0x41,0x41,0x22}, // 'C'
    {0x7F,0x41,0x41,0x22,0x1C}, // 'D'
    {0x7F,0x49,0x49,0x49,0x41}, // 'E'
    {0x7F,0x09,0x09,0x09,0x01}, // 'F'
    {0x3E,0x41,0x49,0x49,0x7A}, // 'G'
    {0x7F,0x08,0x08,0x08,0x7F}, // 'H'
    {0x00,0x41,0x7F,0x41,0x00}, // 'I'
    {0x20,0x40,0x41,0x3F,0x01}, // 'J'
    {0x7F,0x08,0x14,0x22,0x41}, // 'K'
    {0x7F,0x40,0x40,0x40,0x40}, // 'L'
    {0x7F,0x02,0x0C,0x02,0x7F}, // 'M'
    {0x7F,0x04,0x08,0x10,0x7F}, // 'N'
    {0x3E,0x41,0x41,0x41,0x3E}, // 'O'
    {0x7F,0x09,0x09,0x09,0x06}, // 'P'
    {0x3E,0x41,0x51,0x21,0x5E}, // 'Q'
    {0x7F,0x09,0x19,0x29,0x46}, // 'R'
    {0x46,0x49,0x49,0x49,0x31}, // 'S'
    {0x01,0x01,0x7F,0x01,0x01}, // 'T'
    {0x3F,0x40,0x40,0x40,0x3F}, // 'U'
    {0x1F,0x20,0x40,0x20,0x1F}, // 'V'
    {0x3F,0x40,0x38,0x40,0x3F}, // 'W'
    {0x63,0x14,0x08,0x14,0x63}, // 'X'
    {0x07,0x08,0x70,0x08,0x07}, // 'Y'
    {0x61,0x51,0x49,0x45,0x43}, // 'Z'
    {0x00,0x7F,0x41,0x41,0x00}, // '['
    {0x02,0x04,0x08,0x10,0x20}, // '\'
    {0x00,0x41,0x41,0x7F,0x00}, // ']'
    {0x04,0x02,0x01,0x02,0x04}, // '^'
    {0x40,0x40,0x40,0x40,0x40}, // '_'
    {0x00,0x01,0x02,0x04,0x00}, // '`'
    {0x20,0x54,0x54,0x54,0x78}, // 'a'
    {0x7F,0x48,0x44,0x44,0x38}, // 'b'
    {0x38,0x44,0x44,0x44,0x20}, // 'c'
    {0x38,0x44,0x44,0x48,0x7F}, // 'd'
    {0x38,0x54,0x54,0x54,0x18}, // 'e'
    {0x08,0x7E,0x09,0x01,0x02}, // 'f'
    {0x0C,0x52,0x52,0x52,0x3E}, // 'g'
    {0x7F,0x08,0x04,0x04,0x78}, // 'h'
    {0x00,0x44,0x7D,0x40,0x00}, // 'i'
    {0x20,0x40,0x44,0x3D,0x00}, // 'j'
    {0x7F,0x10,0x28,0x44,0x00}, // 'k'
    {0x00,0x41,0x7F,0x40,0x00}, // 'l'
    {0x7C,0x04,0x18,0x04,0x78}, // 'm'
    {0x7C,0x08,0x04,0x04,0x78}, // 'n'
    {0x38,0x44,0x44,0x44,0x38}, // 'o'
    {0x7C,0x14,0x14,0x14,0x08}, // 'p'
    {0x08,0x14,0x14,0x18,0x7C}, // 'q'
    {0x7C,0x08,0x04,0x04,0x08}, // 'r'
    {0x48,0x54,0x54,0x54,0x20}, // 's'
    {0x04,0x3F,0x44,0x40,0x20}, // 't'
    {0x3C,0x40,0x40,0x20,0x7C}, // 'u'
    {0x1C,0x20,0x40,0x20,0x1C}, // 'v'
    {0x3C,0x40,0x30,0x40,0x3C}, // 'w'
    {0x44,0x28,0x10,0x28,0x44}, // 'x'
    {0x0C,0x50,0x50,0x50,0x3C}, // 'y'
    {0x44,0x64,0x54,0x4C,0x44}, // 'z'
    {0x00,0x08,0x36,0x41,0x00}, // '{'
    {0x00,0x00,0x7F,0x00,0x00}, // '|'
    {0x00,0x41,0x36,0x08,0x00}, // '}'
    {0x10,0x08,0x08,0x10,0x08}, // '~'
};

/* ─── OLED String Display ───────────────────────────────────────────────────
   FIX 3 (cont): Replaced dummy {0x7F} pattern with font5x7 lookup.
   Each character is rendered using its 5-byte column bitmap from the table.
   Characters outside printable ASCII range are shown as a space. */
void OLED_ShowString(char *str)
{
    OLED_Clear();

    OLED_Command(0xB0);              // Start on page 0
    OLED_Command(0x00);              // Column start low nibble = 0
    OLED_Command(0x10);              // Column start high nibble = 0

    while (*str)
    {
        uint8_t c = (uint8_t)*str;

        if (c >= 0x20 && c <= 0x7E)
        {
            /* Look up the 5-column glyph from font table */
            uint8_t glyph[5];
            memcpy(glyph, font5x7[c - 0x20], 5);
            OLED_Data(glyph, 5);
        }
        else
        {
            /* For unsupported characters, display blank space */
            uint8_t blank[5] = {0x00, 0x00, 0x00, 0x00, 0x00};
            OLED_Data(blank, 5);
        }

        /* 1-pixel gap between characters */
        uint8_t gap = 0x00;
        OLED_Data(&gap, 1);

        str++;
    }
}

/* ─── HELLO Bitmap (hardcoded for startup screen) ──────────────────────────
   FIX 4: L glyph corrected to {0x7F,0x40,0x40,0x40,0x40} which was already
   right in the original. Keeping as-is — used only in startup OLED_ShowHello. */
const uint8_t hello_text[5][5] = {
    {0x7F,0x08,0x08,0x08,0x7F}, // H
    {0x7F,0x49,0x49,0x49,0x41}, // E
    {0x7F,0x40,0x40,0x40,0x40}, // L
    {0x7F,0x40,0x40,0x40,0x40}, // L
    {0x3E,0x41,0x41,0x41,0x3E}  // O
};

void OLED_ShowHello(void)
{
    OLED_Command(0xB0);              // Page 0
    OLED_Command(0x00);
    OLED_Command(0x10);

    for (int i = 0; i < 5; i++)
    {
        OLED_Data((uint8_t*)hello_text[i], 5);
        uint8_t space = 0x00;
        OLED_Data(&space, 1);
    }
}

/* ─── UART / HC-05 Helpers ──────────────────────────────────────────────────
   FIX 5: Added HC05_Send() as a dedicated function to send status strings
   over UART1 (connected to HC-05 TX/RX pins).
   printf() also routes here via _write(), but HC05_Send() makes the intent
   explicit and avoids relying on printf formatting overhead. */

/* Redirect printf to UART1 (used for debug + HC-05 output) */
int _write(int file, char *ptr, int len)
{
    HAL_UART_Transmit(&huart1, (uint8_t*)ptr, len, HAL_MAX_DELAY);
    return len;
}

/* Send a plain string over UART1 to HC-05 Bluetooth module.
   Call this to push state messages to a connected phone/terminal. */
void HC05_Send(const char *msg)
{
    HAL_UART_Transmit(&huart1, (uint8_t*)msg, strlen(msg), HAL_MAX_DELAY);
}

/* USER CODE END 0 */

/* ─── System State Type ─────────────────────────────────────────────────────*/
typedef enum {
    SYSTEM_OK,
    SENSOR_FAIL,
    RECOVERING
} SystemState;

/* ─── Function Prototypes ───────────────────────────────────────────────────*/
/* NOTE: OLED functions are defined above in USER CODE BEGIN 0.
   Only sensor/system logic prototypes go here. */
uint8_t Check_BMP280(void);
void Handle_System(SystemState state);
void Recover_Sensor(void);
void Read_Buttons(SystemState *state);   // Checks PB12/PB13 and overrides state if pressed

/**
  * @brief  The application entry point.
  * @retval int
  */
int main(void)
{
  /* USER CODE BEGIN 1 */

  /* USER CODE END 1 */

  /* MCU Configuration --------------------------------------------------------*/

  /* Reset of all peripherals, Initializes the Flash interface and the Systick */
  HAL_Init();

  /* USER CODE BEGIN Init */

  /* USER CODE END Init */

  /* Configure the system clock */
  SystemClock_Config();

  /* USER CODE BEGIN SysInit */

  /* USER CODE END SysInit */

  /* Initialize all configured peripherals */
  MX_GPIO_Init();
  MX_I2C1_Init();
  MX_USART1_UART_Init();

  /* USER CODE BEGIN 2 */

  /* FIX 6: Removed duplicate OLED_Init() call. One init is sufficient.
     Previously called twice: once before ShowHello, once before ShowString. */
  OLED_Init();
  OLED_Clear();
  OLED_ShowHello();         // Show "HELLO" bitmap on startup
  HAL_Delay(1000);          // Brief pause so HELLO is visible

  OLED_ShowString("SELF HEAL");   // Trimmed: 128px / 6px per char = ~21 chars max visible
  HC05_Send("SELF-HEALING SYSTEM STARTED\r\n");  // Send startup msg to HC-05
  HAL_Delay(2000);

  /* USER CODE END 2 */

  /* Infinite loop */
  /* USER CODE BEGIN WHILE */

  SystemState state;

  while (1)
  {
      /* Step 1: Determine base state from actual sensor */
      if (Check_BMP280() == OK)
          state = SYSTEM_OK;
      else
          state = SENSOR_FAIL;

      /* Step 2: Check buttons — may override the sensor-derived state.
         PB12 → forces SENSOR_FAIL (simulates fault injection).
         PB13 → forces RECOVERING  (triggers manual recovery sequence).
         btn_fault_override persists across loop iterations until PB13 clears it. */
      Read_Buttons(&state);

      /* Step 3: Act on final state */
      Handle_System(state);

      HAL_Delay(1000);          // Poll interval: 1 second
  }

  /* USER CODE END 3 */
}

/**
  * @brief System Clock Configuration
  * @retval None
  */
void SystemClock_Config(void)
{
  RCC_OscInitTypeDef RCC_OscInitStruct = {0};
  RCC_ClkInitTypeDef RCC_ClkInitStruct = {0};

  /** Initializes the RCC Oscillators according to the specified parameters
  * in the RCC_OscInitTypeDef structure.
  */
  RCC_OscInitStruct.OscillatorType = RCC_OSCILLATORTYPE_HSI;
  RCC_OscInitStruct.HSIState = RCC_HSI_ON;
  RCC_OscInitStruct.HSICalibrationValue = RCC_HSICALIBRATION_DEFAULT;
  RCC_OscInitStruct.PLL.PLLState = RCC_PLL_ON;
  RCC_OscInitStruct.PLL.PLLSource = RCC_PLLSOURCE_HSI_DIV2;
  RCC_OscInitStruct.PLL.PLLMUL = RCC_PLL_MUL16;
  if (HAL_RCC_OscConfig(&RCC_OscInitStruct) != HAL_OK)
  {
    Error_Handler();
  }

  /** Initializes the CPU, AHB and APB buses clocks
  */
  RCC_ClkInitStruct.ClockType = RCC_CLOCKTYPE_HCLK|RCC_CLOCKTYPE_SYSCLK
                              |RCC_CLOCKTYPE_PCLK1|RCC_CLOCKTYPE_PCLK2;
  RCC_ClkInitStruct.SYSCLKSource = RCC_SYSCLKSOURCE_PLLCLK;
  RCC_ClkInitStruct.AHBCLKDivider = RCC_SYSCLK_DIV1;
  RCC_ClkInitStruct.APB1CLKDivider = RCC_HCLK_DIV2;
  RCC_ClkInitStruct.APB2CLKDivider = RCC_HCLK_DIV1;

  if (HAL_RCC_ClockConfig(&RCC_ClkInitStruct, FLASH_LATENCY_2) != HAL_OK)
  {
    Error_Handler();
  }
}

/**
  * @brief I2C1 Initialization Function
  * @param None
  * @retval None
  */
static void MX_I2C1_Init(void)
{

  /* USER CODE BEGIN I2C1_Init 0 */

  /* USER CODE END I2C1_Init 0 */

  /* USER CODE BEGIN I2C1_Init 1 */

  /* USER CODE END I2C1_Init 1 */
  hi2c1.Instance = I2C1;
  hi2c1.Init.ClockSpeed = 100000;
  hi2c1.Init.DutyCycle = I2C_DUTYCYCLE_2;
  hi2c1.Init.OwnAddress1 = 0;
  hi2c1.Init.AddressingMode = I2C_ADDRESSINGMODE_7BIT;
  hi2c1.Init.DualAddressMode = I2C_DUALADDRESS_DISABLE;
  hi2c1.Init.OwnAddress2 = 0;
  hi2c1.Init.GeneralCallMode = I2C_GENERALCALL_DISABLE;
  hi2c1.Init.NoStretchMode = I2C_NOSTRETCH_DISABLE;
  if (HAL_I2C_Init(&hi2c1) != HAL_OK)
  {
    Error_Handler();
  }
  /* USER CODE BEGIN I2C1_Init 2 */

  /* USER CODE END I2C1_Init 2 */

}

/**
  * @brief USART1 Initialization Function
  *        USART1 is used for BOTH debug printf AND HC-05 Bluetooth module.
  *        HC-05 default baud = 9600 (matches this config).
  *        Wiring: STM32 TX (PA9) -> HC-05 RX | STM32 RX (PA10) -> HC-05 TX
  * @param None
  * @retval None
  */
static void MX_USART1_UART_Init(void)
{

  /* USER CODE BEGIN USART1_Init 0 */

  /* USER CODE END USART1_Init 0 */

  /* USER CODE BEGIN USART1_Init 1 */

  /* USER CODE END USART1_Init 1 */
  huart1.Instance = USART1;
  huart1.Init.BaudRate = 9600;          // HC-05 default baud rate
  huart1.Init.WordLength = UART_WORDLENGTH_8B;
  huart1.Init.StopBits = UART_STOPBITS_1;
  huart1.Init.Parity = UART_PARITY_NONE;
  huart1.Init.Mode = UART_MODE_TX_RX;
  huart1.Init.HwFlowCtl = UART_HWCONTROL_NONE;
  huart1.Init.OverSampling = UART_OVERSAMPLING_16;
  if (HAL_UART_Init(&huart1) != HAL_OK)
  {
    Error_Handler();
  }
  /* USER CODE BEGIN USART1_Init 2 */

  /* USER CODE END USART1_Init 2 */

}

/**
  * @brief GPIO Initialization Function
  * @param None
  * @retval None
  */
static void MX_GPIO_Init(void)
{
  GPIO_InitTypeDef GPIO_InitStruct = {0};
  /* USER CODE BEGIN MX_GPIO_Init_1 */

  /* USER CODE END MX_GPIO_Init_1 */

  /* GPIO Ports Clock Enable */
  __HAL_RCC_GPIOC_CLK_ENABLE();
  __HAL_RCC_GPIOB_CLK_ENABLE();
  __HAL_RCC_GPIOA_CLK_ENABLE();

  /*Configure GPIO pin Output Level */
  HAL_GPIO_WritePin(GPIOC, GPIO_PIN_13, GPIO_PIN_RESET); // PC13 = onboard LED

  /*Configure GPIO pin Output Level */
  HAL_GPIO_WritePin(GPIOB, GPIO_PIN_0, GPIO_PIN_RESET);  // PB0 = status LED

  /*Configure GPIO pin : PC13 */
  GPIO_InitStruct.Pin = GPIO_PIN_13;
  GPIO_InitStruct.Mode = GPIO_MODE_OUTPUT_PP;
  GPIO_InitStruct.Pull = GPIO_NOPULL;
  GPIO_InitStruct.Speed = GPIO_SPEED_FREQ_LOW;
  HAL_GPIO_Init(GPIOC, &GPIO_InitStruct);

  /*Configure GPIO pin : PB0 */
  GPIO_InitStruct.Pin = GPIO_PIN_0;
  GPIO_InitStruct.Mode = GPIO_MODE_OUTPUT_PP;
  GPIO_InitStruct.Pull = GPIO_NOPULL;
  GPIO_InitStruct.Speed = GPIO_SPEED_FREQ_LOW;
  HAL_GPIO_Init(GPIOB, &GPIO_InitStruct);

  /*Configure GPIO pins : PB12 PB13 — used as input buttons (optional) */
  GPIO_InitStruct.Pin = GPIO_PIN_12|GPIO_PIN_13;
  GPIO_InitStruct.Mode = GPIO_MODE_INPUT;
  GPIO_InitStruct.Pull = GPIO_PULLUP;
  HAL_GPIO_Init(GPIOB, &GPIO_InitStruct);

  /* USER CODE BEGIN MX_GPIO_Init_2 */

  /* USER CODE END MX_GPIO_Init_2 */
}

/* USER CODE BEGIN 4 */

/* ─── Push Button Handler ────────────────────────────────────────────────────
   Called every loop iteration AFTER sensor check but BEFORE Handle_System.
   Reads PB12 and PB13 with a software debounce (BTN_DEBOUNCE_MS delay + re-read).

   PB12 pressed → sets btn_fault_override = 1, overrides state to SENSOR_FAIL.
                   Simulates a fault even if the real BMP280 is responding.
   PB13 pressed → clears btn_fault_override = 0, overrides state to RECOVERING.
                   Handle_System(RECOVERING) will run Recover_Sensor() and
                   return to normal polling next iteration.

   Both buttons are active LOW (pull-up config): GPIO_PIN_RESET = pressed. */
void Read_Buttons(SystemState *state)
{
    /* ── PB12: Fault Injection ── */
    if (HAL_GPIO_ReadPin(BTN_FAIL_PORT, BTN_FAIL_PIN) == GPIO_PIN_RESET)
    {
        HAL_Delay(BTN_DEBOUNCE_MS);   // Wait for contact bounce to settle
        /* Confirm still held after debounce — avoids false triggers */
        if (HAL_GPIO_ReadPin(BTN_FAIL_PORT, BTN_FAIL_PIN) == GPIO_PIN_RESET)
        {
            btn_fault_override = 1;
            *state = SENSOR_FAIL;
            printf("BTN PB12: Fault injected manually\r\n");
            HC05_Send("[BTN-PB12] MANUAL FAULT INJECTED\r\n");
        }
    }

    /* ── PB13: Manual Recovery ── */
    else if (HAL_GPIO_ReadPin(BTN_RECOVER_PORT, BTN_RECOVER_PIN) == GPIO_PIN_RESET)
    {
        HAL_Delay(BTN_DEBOUNCE_MS);   // Debounce
        if (HAL_GPIO_ReadPin(BTN_RECOVER_PORT, BTN_RECOVER_PIN) == GPIO_PIN_RESET)
        {
            btn_fault_override = 0;   // Clear override so next loop returns to sensor polling
            *state = RECOVERING;
            printf("BTN PB13: Manual recovery triggered\r\n");
            HC05_Send("[BTN-PB13] MANUAL RECOVERY TRIGGERED\r\n");
        }
    }

    /* ── Persistent override: if fault was injected and PB13 not yet pressed ── */
    else if (btn_fault_override == 1)
    {
        /* No button pressed this cycle, but override is still active —
           keep forcing SENSOR_FAIL until PB13 clears it. */
        *state = SENSOR_FAIL;
    }
}

/* ─── BMP280 Check ──────────────────────────────────────────────────────────
   Pings the BMP280 address 3 times with 100ms timeout.
   Returns OK if the device ACKs, FAIL otherwise. */
uint8_t Check_BMP280(void)
{
    if (HAL_I2C_IsDeviceReady(&hi2c1, BMP_ADDR, 3, 100) == HAL_OK)
        return OK;
    else
        return FAIL;
}

/* ─── Self-Healing Recovery ─────────────────────────────────────────────────
   Reinitializes I2C bus to recover from bus hang or sensor freeze.
   Called automatically when SENSOR_FAIL is detected. */
void Recover_Sensor(void)
{
    printf("Recovering...\r\n");
    HC05_Send(">> RECOVERING: Reinitializing I2C bus...\r\n");

    MX_I2C1_Init();     // Re-init I2C peripheral
    HAL_Delay(100);     // Give sensor time to settle after bus reset

    printf("Retry Done\r\n");
    HC05_Send(">> RETRY DONE\r\n");
}

/* ─── System State Handler ──────────────────────────────────────────────────
   Updates OLED display and sends status to HC-05 Bluetooth module.
   FIX 7: Added HC05_Send() calls to each case so all states are visible
   on the connected mobile terminal/app. */
void Handle_System(SystemState state)
{
    switch (state)
    {
        case SYSTEM_OK:
            printf("SYSTEM OK\r\n");
            HC05_Send("[OK] BMP280 ONLINE - SYSTEM OK\r\n");
            OLED_ShowString("SYSTEM OK");
            HAL_GPIO_WritePin(GPIOB, GPIO_PIN_0, GPIO_PIN_RESET); // Status LED OFF (OK)
            break;

        case SENSOR_FAIL:
            printf("SENSOR FAIL\r\n");
            HC05_Send("[FAIL] BMP280 NOT RESPONDING\r\n");
            OLED_ShowString("SENSOR FAIL");
            HAL_GPIO_WritePin(GPIOB, GPIO_PIN_0, GPIO_PIN_SET);   // Status LED ON (fault)
            Recover_Sensor();
            break;

        case RECOVERING:
            /* Reached when PB13 is pressed (manual recovery trigger).
               btn_fault_override has already been cleared in Read_Buttons()
               so next loop iteration returns to normal sensor polling. */
            printf("RECOVERING\r\n");
            HC05_Send("[RECOVERING] Attempting bus reset...\r\n");
            OLED_ShowString("RECOVERING");
            Recover_Sensor();   // Reinit I2C bus and retry
            break;
    }
}

/* USER CODE END 4 */

/**
  * @brief  This function is executed in case of error occurrence.
  * @retval None
  */
void Error_Handler(void)
{
  /* USER CODE BEGIN Error_Handler_Debug */
  /* User can add their own implementation to report the HAL error return state */
  __disable_irq();
  while (1)
  {
  }
  /* USER CODE END Error_Handler_Debug */
}

#ifdef USE_FULL_ASSERT
/**
  * @brief  Reports the name of the source file and the source line number
  *         where the assert_param error has occurred.
  * @param  file: pointer to the source file name
  * @param  line: assert_param error line source number
  * @retval None
  */
void assert_failed(uint8_t *file, uint32_t line)
{
  /* USER CODE BEGIN 6 */
  /* User can add their own implementation to report file name and line number:
     ex: printf("Wrong parameters value: file %s on line %d\r\n", file, line) */
  /* USER CODE END 6 */
}
#endif /* USE_FULL_ASSERT */
