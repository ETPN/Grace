#include "uart_bridge.h"

SemaphoreHandle_t g_uart1_tx_mutex = nullptr;
uint32_t g_uart1_seq = 1;
static portMUX_TYPE g_uart1_seq_mux = portMUX_INITIALIZER_UNLOCKED;

uint32_t uart_next_seq() {
    portENTER_CRITICAL(&g_uart1_seq_mux);
    uint32_t seq = g_uart1_seq++;
    portEXIT_CRITICAL(&g_uart1_seq_mux);
    return seq;
}
