#include <stdint.h>
extern uint32_t _sidata, _sdata, _edata, _sbss, _ebss, _estack; int main(void);
volatile uint32_t g_fault_pc __attribute__((section(".results")));
void Default_Handler(void) { for (;;) {} }
void HardFault_C(uint32_t *sp) { g_fault_pc = sp[6]; for (;;) {} }
__attribute__((naked)) void HardFault_Handler(void) { __asm volatile("mov r0, sp\n b HardFault_C"); }
void DMA2_Stream0_IRQHandler(void); void DMA2_Stream5_IRQHandler(void); void TIM1_UP_IRQHandler(void);
void TIM3_IRQHandler(void); void DMA1_Stream3_IRQHandler(void);
void TIM4_IRQHandler(void) __attribute__((weak, alias("Default_Handler")));
void TIM5_IRQHandler(void) __attribute__((weak, alias("Default_Handler")));
void TIM2_IRQHandler(void) __attribute__((weak, alias("Default_Handler")));
void DMA2_Stream3_IRQHandler(void) __attribute__((weak, alias("Default_Handler")));
void DMA2_Stream2_IRQHandler(void) __attribute__((weak, alias("Default_Handler")));
void Reset_Handler(void)
{
    uint32_t *s = &_sidata, *d = &_sdata; while (d < &_edata) *d++ = *s++;
    for (d = &_sbss; d < &_ebss; ) *d++ = 0;
    g_fault_pc = 0;
    *(volatile uint32_t *)0xE000ED88 |= 0xFu << 20; __asm volatile("dsb\n isb");
    main(); for (;;) {}
}
__attribute__((section(".isr_vector"), used)) void (*const vec[16 + 86])(void) = {
    (void (*)(void))&_estack, Reset_Handler, Default_Handler, HardFault_Handler, HardFault_Handler, HardFault_Handler, HardFault_Handler,
    [16 + 58] = DMA2_Stream2_IRQHandler, [16 + 28] = TIM2_IRQHandler, [16 + 59] = DMA2_Stream3_IRQHandler, [16 + 14] = DMA1_Stream3_IRQHandler, [16 + 29] = TIM3_IRQHandler, [16 + 30] = TIM4_IRQHandler, [16 + 50] = TIM5_IRQHandler,
    [16 + 25] = TIM1_UP_IRQHandler, [16 + 56] = DMA2_Stream0_IRQHandler, [16 + 68] = DMA2_Stream5_IRQHandler };
