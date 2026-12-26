/**
 * @file startup.cpp
 * @brief What runs before main() on a Cortex-M: the vector table and the reset handler
 */

#include <stdint.h>

extern "C" {

// From the linker script: where the sections begin and end. They are addresses, not variables with a value.
extern uint32_t _estack[];
extern uint32_t _sidata[];
extern uint32_t _sdata[];
extern uint32_t _edata[];
extern uint32_t _sbss[];
extern uint32_t _ebss[];
extern void (*__init_array_start[])();
extern void (*__init_array_end[])();

int main();
void Uart0Handler();
void SysTickHandler();

void ResetHandler() {
  // Initialised variables are copied from flash, the others start at zero
  // (the linker script aligns every one of these to four bytes, so the loops end exactly on their limits)
  const uint32_t *source = _sidata;
  for (uint32_t *target = _sdata; target != _edata; ++target) {
    *target = *source++;
  }
  for (uint32_t *target = _sbss; target != _ebss; ++target) {
    *target = 0;
  }
  // Constructors of global objects: the Modbus session and the device's data
  for (void (**constructor)() = __init_array_start; constructor != __init_array_end; ++constructor) {
    (*constructor)();
  }
  main();
  for (;;) {
  }
}

/** @brief A fault, or an interrupt nobody handles: stop here, where a debugger finds it. */
void DefaultHandler() {
  for (;;) {
  }
}

// A pure virtual function that is called. It cannot be, but the compiler asks for this function, and the one from
// the C++ library brings 60 kB of error reporting with it.
void __cxa_pure_virtual() {
  DefaultHandler();
}

struct VectorTable {
  uint32_t *initial_stack;
  void (*exceptions[15])();
  void (*interrupts[6])();
};

__attribute__((section(".vectors"), used)) extern const VectorTable kVectors = {
    _estack,
    {
        ResetHandler,
        DefaultHandler,  // NMI
        DefaultHandler,  // hard fault
        DefaultHandler,  // memory management fault
        DefaultHandler,  // bus fault
        DefaultHandler,  // usage fault
        nullptr,
        nullptr,
        nullptr,
        nullptr,
        DefaultHandler,  // SVCall
        DefaultHandler,  // debug monitor
        nullptr,
        DefaultHandler,  // PendSV
        SysTickHandler,
    },
    {
        DefaultHandler,  // 0: GPIO port A
        DefaultHandler,  // 1: GPIO port B
        DefaultHandler,  // 2: GPIO port C
        DefaultHandler,  // 3: GPIO port D
        DefaultHandler,  // 4: GPIO port E
        Uart0Handler,    // 5: UART0
    },
};

}  // extern "C"
