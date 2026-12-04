/**
 * Бинарные часы наручные
 * МК: STM32F103C8T6 (ARM Cortex-M3), тактирование: встроенный HSI 8 МГц
 *
 * Индикация (порт GPIOA, 13 светодиодов, BCD-код, 24-часовой формат):
 *   PA0..PA3   - единицы минут (D1..D4)
 *   PA4..PA6   - десятки минут (D5..D7)
 *   PA7..PA10  - единицы часов (D8..D11)
 *   PA11..PA12 - десятки часов (D12..D13)
 * Кнопки (активный уровень - низкий, внешняя подтяжка к VDD):
 *   PB13 - минуты, PB14 - часы (внешнее прерывание EXTI13/EXTI14)
 */

#include <stdint.h>

/* ---- Минимальное описание регистров STM32F103 (вместо stm32f1xx.h) ---- */
#define __IO volatile

typedef struct { __IO uint32_t CRL, CRH, IDR, ODR, BSRR, BRR, LCKR; } GPIO_TypeDef;
typedef struct { __IO uint32_t CR, CFGR, CIR, APB2RSTR, APB1RSTR, AHBENR,
                               APB2ENR, APB1ENR, BDCR, CSR; } RCC_TypeDef;
typedef struct { __IO uint32_t EVCR, MAPR, EXTICR[4]; } AFIO_TypeDef;
typedef struct { __IO uint32_t IMR, EMR, RTSR, FTSR, SWIER, PR; } EXTI_TypeDef;
typedef struct { __IO uint32_t CTRL, LOAD, VAL, CALIB; } SysTick_TypeDef;

#define GPIOA    ((GPIO_TypeDef *)    0x40010800UL)
#define GPIOB    ((GPIO_TypeDef *)    0x40010C00UL)
#define RCC      ((RCC_TypeDef *)     0x40021000UL)
#define AFIO     ((AFIO_TypeDef *)    0x40010000UL)
#define EXTI     ((EXTI_TypeDef *)    0x40010400UL)
#define SysTick  ((SysTick_TypeDef *) 0xE000E010UL)

#define RCC_APB2ENR_AFIOEN   (1u << 0)
#define RCC_APB2ENR_IOPAEN   (1u << 2)
#define RCC_APB2ENR_IOPBEN   (1u << 3)

#define EXTI_IMR_MR13        (1u << 13)
#define EXTI_IMR_MR14        (1u << 14)
#define EXTI_FTSR_TR13       (1u << 13)
#define EXTI_FTSR_TR14       (1u << 14)
#define EXTI_PR_PR13         (1u << 13)
#define EXTI_PR_PR14         (1u << 14)

#define GPIO_IDR_IDR13       (1u << 13)
#define GPIO_IDR_IDR14       (1u << 14)

#define SysTick_CTRL_ENABLE_Msk   (1u << 0)
#define SysTick_CTRL_TICKINT_Msk  (1u << 1)

#define EXTI15_10_IRQn  40u
static inline void NVIC_EnableIRQ(uint32_t irq)
{
    *(volatile uint32_t *)(0xE000E100UL + 4u * (irq >> 5)) = 1u << (irq & 31u);
}
#define __WFI()  __asm volatile ("wfi")

/* Заглушка: стартап-файл вызывает SystemInit, а тактирование нам менять не нужно
   (после сброса МК работает от встроенного генератора HSI, 8 МГц) */
void SystemInit(void) { }
/* ----------------------------------------------------------------------- */

#define LED_MASK  0x1FFFu   /* PA0..PA12 */
#define SHOW_SEC  5u        /* время показа времени, с */

static volatile uint8_t hours = 12, minutes = 0, seconds = 0;
static volatile uint8_t show_left = 0;   /* сколько секунд ещё показывать время */

/* Преобразование времени в BCD-слово для порта A */
static uint16_t time_to_leds(uint8_t h, uint8_t m)
{
    uint16_t v = 0;
    v |= (uint16_t)(m % 10) << 0;   /* PA0..PA3   единицы минут */
    v |= (uint16_t)(m / 10) << 4;   /* PA4..PA6   десятки минут */
    v |= (uint16_t)(h % 10) << 7;   /* PA7..PA10  единицы часов */
    v |= (uint16_t)(h / 10) << 11;  /* PA11..PA12 десятки часов */
    return v;
}

/* Вывод на светодиоды (или гашение, если показ окончен) */
static void display_update(void)
{
    uint32_t odr = GPIOA->ODR & ~LED_MASK;
    if (show_left) odr |= time_to_leds(hours, minutes);
    GPIOA->ODR = odr;
}

static void gpio_init(void)
{
    RCC->APB2ENR |= RCC_APB2ENR_IOPAEN | RCC_APB2ENR_IOPBEN | RCC_APB2ENR_AFIOEN;
    GPIOA->CRL = 0x22222222u;                               /* PA0..PA7: push-pull, 2 МГц */
    GPIOA->CRH = (GPIOA->CRH & 0xFFF00000u) | 0x00022222u;  /* PA8..PA12; PA13..PA15 не трогаем */
    GPIOA->ODR &= ~LED_MASK;
    GPIOB->CRH = (GPIOB->CRH & 0xF00FFFFFu) | 0x04400000u;  /* PB13, PB14: вход без подтяжки */
}

static void exti_init(void)
{
    AFIO->EXTICR[3] = (AFIO->EXTICR[3] & ~0x0FF0u) | (0x1u << 4) | (0x1u << 8); /* EXTI13/14 -> порт B */
    EXTI->FTSR |= EXTI_FTSR_TR13 | EXTI_FTSR_TR14;          /* спадающий фронт */
    EXTI->IMR  |= EXTI_IMR_MR13  | EXTI_IMR_MR14;
    NVIC_EnableIRQ(EXTI15_10_IRQn);
}

static void systick_init(void)
{
    SysTick->LOAD = 8000000u - 1u;                          /* HCLK = 8 МГц -> прерывание 1 Гц */
    SysTick->VAL  = 0;
    SysTick->CTRL = (1u << 2)                               /* CLKSOURCE = HCLK */
                  | SysTick_CTRL_TICKINT_Msk
                  | SysTick_CTRL_ENABLE_Msk;
}

/* Раз в секунду: ход часов и отсчёт времени показа */
void SysTick_Handler(void)
{
    if (++seconds >= 60) {
        seconds = 0;
        if (++minutes >= 60) {
            minutes = 0;
            if (++hours >= 24) hours = 0;
        }
    }
    if (show_left) {
        show_left--;
        display_update();
    }
}

/* Нажатие кнопки: показать время, а если оно уже показано - скорректировать */
void EXTI15_10_IRQHandler(void)
{
    uint32_t pr = EXTI->PR & (EXTI_PR_PR13 | EXTI_PR_PR14);
    EXTI->PR = pr;                                          /* сброс флагов записью 1 */

    for (volatile uint32_t i = 0; i < 20000u; i++) { }      /* антидребезг */

    if (show_left) {
        if ((pr & EXTI_PR_PR13) && !(GPIOB->IDR & GPIO_IDR_IDR13)) {
            minutes = (uint8_t)((minutes + 1u) % 60u);
            seconds = 0;
        }
        if ((pr & EXTI_PR_PR14) && !(GPIOB->IDR & GPIO_IDR_IDR14)) {
            hours = (uint8_t)((hours + 1u) % 24u);
        }
    }
    show_left = SHOW_SEC;
    display_update();
}

int main(void)
{
    gpio_init();
    exti_init();
    systick_init();

    for (;;) {
        __WFI();                                            /* спящий режим до прерывания */
    }
}
