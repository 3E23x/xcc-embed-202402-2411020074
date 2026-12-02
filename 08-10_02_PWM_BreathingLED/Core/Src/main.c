/* USER CODE BEGIN Header */
/**
  ******************************************************************************
  * @file           : main.c
  * @brief          : 实验4  PWM 调光与按键控制呼吸灯（单文件完整版）
  * @note           硬件：STM32F407ZET6
  *                    L7  -> PF6，TIM10_CH1 复用输出(AF3)，低电平点亮
  *                    K1  -> PE0，上拉，下降沿外部中断
  *                    TIM6 -> 1 ms 应用节拍
  *
  *                 结构：
  *                    EXTI0 回调   只记录按键候选事件
  *                    TIM6 回调    只让 app_ms++
  *                    主循环       取事件、1ms 采样消抖、切模式、更新 CCR1
  *                    TIM10 硬件   按 PSC/ARR/CCR1 自动输出 PWM
  ******************************************************************************
  */
/* USER CODE END Header */
/* Includes ------------------------------------------------------------------*/
#include "main.h"

/* Private includes ----------------------------------------------------------*/
/* USER CODE BEGIN Includes */

/* USER CODE END Includes */

/* Private typedef -----------------------------------------------------------*/
/* USER CODE BEGIN PTD */

/* USER CODE END PTD */

/* Private define ------------------------------------------------------------*/
/* USER CODE BEGIN PD */

/* ========================= PWM 参数（TIM10_CH1） ==========================
 * 输入时钟 168 MHz(APB2 定时器时钟)，PSC=20，ARR=799
 *   f_PWM = 168 MHz / (20+1) / (799+1) = 10 kHz      周期 100 us
 * CCR1 取 0..800，OC1 低极性 + L7 低电平点亮
 *   有效(点亮)占空比 = CCR1 / 800
 *   CCR1 = 0 -> 熄灭，200 -> 25%，400 -> 50%，800 -> 100% 常亮
 * ========================================================================= */
#define PWM_MAX             800u
#define PWM_STEP            4u      /* 呼吸每次改变的 CCR1 步长 */

/* 呼吸更新间隔：5 ms -> 完整周期 2 s；10 ms -> 完整周期 4 s（任务4） */
#define BREATH_STEP_MS_2S   5u
#define BREATH_STEP_MS_4S   10u
#define BREATH_STEP_MS      BREATH_STEP_MS_2S

#define BLINK_HALF_MS       500u    /* 闪烁翻转间隔，完整周期约 1 s */
#define KEY_DEBOUNCE_MS     20u     /* 按键消抖采样次数(1 ms 一次) */

/* 固定占空比单项测试(任务1)：置 1 后停用灯效与按键，只输出 FIXED_DUTY 值 */
#define FIXED_DUTY_TEST     0
#define FIXED_DUTY_VALUE    400u

/* USER CODE END PD */

/* Private macro -------------------------------------------------------------*/
/* USER CODE BEGIN PM */

/* USER CODE END PM */

/* Private variables ---------------------------------------------------------*/
TIM_HandleTypeDef htim6;
TIM_HandleTypeDef htim10;

/* USER CODE BEGIN PV */
/* ---- 中断与主循环共享 ---- */
static volatile uint32_t app_ms     = 0;   /* 1 ms 应用节拍，只由 TIM6 中断递增 */
static volatile uint8_t  key_event  = 0;   /* 1 = 捕获到按键候选边沿 */

/* ---- 只由主循环访问 ---- */
static uint8_t  work_mode   = 0;           /* 0=常亮 1=闪烁 2=呼吸 */
static uint32_t effect_base = 0;           /* 灯效计时基准 */
static uint16_t pwm_level   = 0;           /* 当前 CCR1 */
static int8_t   breath_dir  = 1;           /* 呼吸方向 +1 变亮 -1 变暗 */
static uint8_t  blink_on    = 0;           /* 闪烁当前是否点亮 */
static uint32_t poll_ms     = 0;           /* 上次服务的毫秒数 */

static uint8_t  key_armed   = 0;           /* 已收到候选事件，正在采样窗口内 */
static uint8_t  key_holding = 0;           /* 已确认按下，等待释放 */
static uint16_t key_cnt     = 0;           /* 连续同电平采样计数 */
/* USER CODE END PV */

/* Private function prototypes -----------------------------------------------*/
void SystemClock_Config(void);
static void MX_GPIO_Init(void);
static void MX_TIM6_Init(void);
static void MX_TIM10_Init(void);
/* USER CODE BEGIN PFP */

/* USER CODE END PFP */

/* Private user code ---------------------------------------------------------*/
/* USER CODE BEGIN 0 */

/* 写 CCR1：开启预装载后，新值在下一个更新事件(100 us)才生效，不会产生窄脉冲 */
static void pwm_set(uint16_t ccr)
{
  __HAL_TIM_SET_COMPARE(&htim10, TIM_CHANNEL_1, ccr);
  pwm_level = ccr;
}

/* 进入某个模式：重置亮度、方向和计时基准，保证切换后现象稳定可重复 */
static void effect_enter(uint8_t mode)
{
  work_mode     = mode;
  effect_base   = app_ms;   /* 以切换时刻为新基准，不沿用上一模式的相位 */
  breath_dir    = 1;

  switch (mode)
  {
    case 0:                 /* 常亮 */
      pwm_set(PWM_MAX);
      break;
    case 1:                 /* 闪烁：先点亮，500 ms 后熄灭 */
      blink_on = 1;
      pwm_set(PWM_MAX);
      break;
    default:                /* 呼吸：从最暗开始，先变亮 */
      pwm_set(0);
      break;
  }
}

/* 0 -> 1 -> 2 -> 0 循环切换 */
static void effect_next(void)
{
  effect_enter((uint8_t)((work_mode + 1u) % 3u));
}

/* 取走候选事件并清零：读 + 清零是两步，用很短临界区保护，避免丢事件 */
static uint8_t key_take_event(void)
{
  uint8_t  evt;
  uint32_t primask = __get_PRIMASK();

  __disable_irq();
  evt       = key_event;
  key_event = 0;
  if (primask == 0u)
  {
    __enable_irq();
  }
  return evt;
}

/* 按键采样状态机：每 1 ms 调用一次，完全非阻塞 */
static void key_sample_1ms(void)
{
  GPIO_PinState level = HAL_GPIO_ReadPin(K1_GPIO_Port, K1_Pin);

  if (key_holding != 0u)
  {
    /* 已确认按下：连续 20 次高电平采样才算释放 */
    if (level == GPIO_PIN_SET)
    {
      if (++key_cnt >= KEY_DEBOUNCE_MS)
      {
        key_holding = 0u;
        key_cnt     = 0u;
      }
    }
    else
    {
      key_cnt = 0u;
    }
    return;
  }

  if (key_armed == 0u)
  {
    return;                 /* 没有候选事件就不采样 */
  }

  /* 候选事件之后：连续 20 次低电平采样才确认一次按下 */
  if (level == GPIO_PIN_RESET)
  {
    if (++key_cnt >= KEY_DEBOUNCE_MS)
    {
      key_cnt     = 0u;
      key_armed   = 0u;
      key_holding = 1u;     /* 锁定本次按下：按住不放不会重复切换 */
#if (FIXED_DUTY_TEST)
      /* 固定占空比测试期间不切换模式，避免覆盖测试值 */
#else
      effect_next();
#endif
    }
  }
  else
  {
    key_armed = 0u;         /* 抖动回到高电平，本次候选作废 */
    key_cnt   = 0u;
  }
}

/* 按当前模式和时间条件更新 CCR1，不使用任何阻塞延时 */
static void effect_update(uint32_t now)
{
#if (FIXED_DUTY_TEST)
  (void)now;
#else
  int32_t lvl;

  switch (work_mode)
  {
    case 0:                 /* 常亮：CCR1 保持 800，无需动作 */
      break;

    case 1:                 /* 闪烁 */
      if ((now - effect_base) >= BLINK_HALF_MS)
      {
        effect_base += BLINK_HALF_MS;   /* 累加基准，长时间运行不漂移 */
        blink_on = (uint8_t)(blink_on == 0u);
        pwm_set(blink_on ? PWM_MAX : 0u);
      }
      break;

    default:                /* 呼吸 */
      if ((now - effect_base) >= BREATH_STEP_MS)
      {
        effect_base += BREATH_STEP_MS;
        lvl = (int32_t)pwm_level + (int32_t)breath_dir * (int32_t)PWM_STEP;

        if (lvl >= (int32_t)PWM_MAX)
        {
          lvl        = (int32_t)PWM_MAX;   /* 到最亮后转折变暗 */
          breath_dir = -1;
        }
        else if (lvl <= 0)
        {
          lvl        = 0;                  /* 到最暗后转折变亮 */
          breath_dir = 1;
        }
        pwm_set((uint16_t)lvl);
      }
      break;
  }
#endif
}

/* 主循环服务：取事件 -> 消抖 -> 按时间更新灯效（每 1 ms 执行一次内容） */
static void app_poll(void)
{
  uint32_t now = app_ms;

  if (now == poll_ms)
  {
    return;                 /* 主循环比 1 ms 快很多，限制服务频率 */
  }
  poll_ms = now;

  if (key_take_event() != 0u)
  {
    key_armed = 1u;
    key_cnt   = 0u;
  }

  key_sample_1ms();
  effect_update(now);
}
/* USER CODE END 0 */

/**
  * @brief  The application entry point.
  * @retval int
  */
int main(void)
{
  /* USER CODE BEGIN 1 */

  /* USER CODE END 1 */

  /* MCU Configuration--------------------------------------------------------*/

  /* Reset of all peripherals, Initializes the Flash interface and the Systick. */
  HAL_Init();

  /* USER CODE BEGIN Init */

  /* USER CODE END Init */

  /* Configure the system clock */
  SystemClock_Config();

  /* USER CODE BEGIN SysInit */

  /* USER CODE END SysInit */

  /* Initialize all configured peripherals */
  MX_GPIO_Init();
  MX_TIM6_Init();
  MX_TIM10_Init();
  /* USER CODE BEGIN 2 */
  app_ms     = 0u;
  key_event  = 0u;
  poll_ms    = 0u;
  key_armed  = 0u;
  key_holding = 0u;
  key_cnt    = 0u;
  pwm_level  = 0u;
  breath_dir = 1;
  blink_on   = 0u;

  HAL_TIM_Base_Start_IT(&htim6);                 /* 启动 1 ms 应用节拍 */
  HAL_TIM_PWM_Start(&htim10, TIM_CHANNEL_1);     /* 启动 PWM 输出 */

#if (FIXED_DUTY_TEST)
  pwm_set(FIXED_DUTY_VALUE);                     /* 任务1：固定比较值 */
#else
  effect_enter(0);                               /* 上电默认常亮 */
#endif
  /* USER CODE END 2 */

  /* Infinite loop */
  /* USER CODE BEGIN WHILE */
  while (1)
  {
    /* USER CODE END WHILE */

    /* USER CODE BEGIN 3 */
    app_poll();            /* 取事件、消抖、切模式、更新 CCR1，全程非阻塞 */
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

  /** Configure the main internal regulator output voltage
  */
  __HAL_RCC_PWR_CLK_ENABLE();
  __HAL_PWR_VOLTAGESCALING_CONFIG(PWR_REGULATOR_VOLTAGE_SCALE1);

  /** Initializes the RCC Oscillators according to the specified parameters
  * in the RCC_OscInitTypeDef structure.
  */
  RCC_OscInitStruct.OscillatorType = RCC_OSCILLATORTYPE_HSI;
  RCC_OscInitStruct.HSIState = RCC_HSI_ON;
  RCC_OscInitStruct.HSICalibrationValue = RCC_HSICALIBRATION_DEFAULT;
  RCC_OscInitStruct.PLL.PLLState = RCC_PLL_ON;
  RCC_OscInitStruct.PLL.PLLSource = RCC_PLLSOURCE_HSI;
  RCC_OscInitStruct.PLL.PLLM = 8;
  RCC_OscInitStruct.PLL.PLLN = 168;
  RCC_OscInitStruct.PLL.PLLP = RCC_PLLP_DIV2;
  RCC_OscInitStruct.PLL.PLLQ = 4;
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
  RCC_ClkInitStruct.APB1CLKDivider = RCC_HCLK_DIV4;
  RCC_ClkInitStruct.APB2CLKDivider = RCC_HCLK_DIV2;

  if (HAL_RCC_ClockConfig(&RCC_ClkInitStruct, FLASH_LATENCY_5) != HAL_OK)
  {
    Error_Handler();
  }
}

/**
  * @brief TIM6 Initialization Function
  * @param None
  * @retval None
  */
static void MX_TIM6_Init(void)
{

  /* USER CODE BEGIN TIM6_Init 0 */

  /* USER CODE END TIM6_Init 0 */

  TIM_MasterConfigTypeDef sMasterConfig = {0};

  /* USER CODE BEGIN TIM6_Init 1 */

  /* USER CODE END TIM6_Init 1 */
  htim6.Instance = TIM6;
  htim6.Init.Prescaler = 83;
  htim6.Init.CounterMode = TIM_COUNTERMODE_UP;
  htim6.Init.Period = 999;
  htim6.Init.AutoReloadPreload = TIM_AUTORELOAD_PRELOAD_DISABLE;
  if (HAL_TIM_Base_Init(&htim6) != HAL_OK)
  {
    Error_Handler();
  }
  sMasterConfig.MasterOutputTrigger = TIM_TRGO_RESET;
  sMasterConfig.MasterSlaveMode = TIM_MASTERSLAVEMODE_DISABLE;
  if (HAL_TIMEx_MasterConfigSynchronization(&htim6, &sMasterConfig) != HAL_OK)
  {
    Error_Handler();
  }
  /* USER CODE BEGIN TIM6_Init 2 */

  /* USER CODE END TIM6_Init 2 */

}

/**
  * @brief TIM10 Initialization Function
  * @param None
  * @retval None
  */
static void MX_TIM10_Init(void)
{

  /* USER CODE BEGIN TIM10_Init 0 */

  /* USER CODE END TIM10_Init 0 */

  TIM_OC_InitTypeDef sConfigOC = {0};

  /* USER CODE BEGIN TIM10_Init 1 */

  /* USER CODE END TIM10_Init 1 */
  htim10.Instance = TIM10;
  htim10.Init.Prescaler = 20;
  htim10.Init.CounterMode = TIM_COUNTERMODE_UP;
  htim10.Init.Period = 799;
  htim10.Init.ClockDivision = TIM_CLOCKDIVISION_DIV1;
  htim10.Init.AutoReloadPreload = TIM_AUTORELOAD_PRELOAD_DISABLE;
  if (HAL_TIM_Base_Init(&htim10) != HAL_OK)
  {
    Error_Handler();
  }
  if (HAL_TIM_PWM_Init(&htim10) != HAL_OK)
  {
    Error_Handler();
  }
  sConfigOC.OCMode = TIM_OCMODE_PWM1;
  sConfigOC.Pulse = 0;
  sConfigOC.OCPolarity = TIM_OCPOLARITY_HIGH;
  sConfigOC.OCFastMode = TIM_OCFAST_DISABLE;
  if (HAL_TIM_PWM_ConfigChannel(&htim10, &sConfigOC, TIM_CHANNEL_1) != HAL_OK)
  {
    Error_Handler();
  }
  /* USER CODE BEGIN TIM10_Init 2 */
  /* 本板 L7 低电平点亮，按要求把 OC1 改为低极性：
   * PWM Mode 1 下 CNT < CCR1 输出低电平，于是 有效(点亮)占空比 = CCR1/800。
   * （CCR1 预装载由 HAL_TIM_PWM_ConfigChannel 内部置 CCMR1.OC1PE） */
  sConfigOC.OCPolarity = TIM_OCPOLARITY_LOW;
  if (HAL_TIM_PWM_ConfigChannel(&htim10, &sConfigOC, TIM_CHANNEL_1) != HAL_OK)
  {
    Error_Handler();
  }
  /* USER CODE END TIM10_Init 2 */
  HAL_TIM_MspPostInit(&htim10);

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
  __HAL_RCC_GPIOF_CLK_ENABLE();
  __HAL_RCC_GPIOH_CLK_ENABLE();
  __HAL_RCC_GPIOA_CLK_ENABLE();
  __HAL_RCC_GPIOE_CLK_ENABLE();

  /*Configure GPIO pin : K1_Pin */
  GPIO_InitStruct.Pin = K1_Pin;
  GPIO_InitStruct.Mode = GPIO_MODE_IT_FALLING;
  GPIO_InitStruct.Pull = GPIO_PULLUP;
  HAL_GPIO_Init(K1_GPIO_Port, &GPIO_InitStruct);

  /* EXTI interrupt init*/
  HAL_NVIC_SetPriority(EXTI0_IRQn, 2, 0);
  HAL_NVIC_EnableIRQ(EXTI0_IRQn);

  /* USER CODE BEGIN MX_GPIO_Init_2 */

  /* USER CODE END MX_GPIO_Init_2 */
}

/* USER CODE BEGIN 4 */
/**
  * @brief  TIM6 更新中断回调：只推进 1 ms 应用节拍
  */
void HAL_TIM_PeriodElapsedCallback(TIM_HandleTypeDef *htim)
{
  if (htim->Instance == TIM6)   /* 判断事件来源，避免多定时器共用回调时混淆 */
  {
    app_ms++;
  }
}

/**
  * @brief  EXTI 中断回调：只记录按键候选边沿，不做消抖、不跑灯效
  */
void HAL_GPIO_EXTI_Callback(uint16_t GPIO_Pin)
{
  if (GPIO_Pin == K1_Pin)
  {
    key_event = 1u;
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
  /* User can add his own implementation to report the HAL error return state */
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
  /* User can add his own implementation to report the file name and line number,
     ex: printf("Wrong parameters value: file %s on line %d\r\n", file, line) */
  /* USER CODE END 6 */
}
#endif /* USE_FULL_ASSERT */
