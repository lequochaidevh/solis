#include <stdint.h>

#define RCC_AHB1ENR (*(volatile uint32_t *)0x40023830)
#define RCC_APB1ENR (*(volatile uint32_t *)0x40023840)
#define USART2_SR   (*(volatile uint32_t *)0x40004400)
#define USART2_DR   (*(volatile uint32_t *)0x40004404)
#define USART2_BRR  (*(volatile uint32_t *)0x40004408)
#define USART2_CR1  (*(volatile uint32_t *)0x4000440C)

extern uint32_t _sidata, _sdata, _edata, _sbss, _ebss;

static int temp_x10   = 350; /* Start at 35.0 C so cooling is immediately observable */
static int target_x10 = 250; /* Auto-shutoff threshold: 25.0 C */
static int fan_on     = 0;   /* 0 = OFF, 1 = ON */

static void init_ram(void) {
    uint32_t *src = &_sidata;
    uint32_t *dst = &_sdata;
    while (dst < &_edata) *dst++ = *src++;
    dst = &_sbss;
    while (dst < &_ebss) *dst++ = 0;
}

static void uart_putc(char c) {
    while (!(USART2_SR & (1 << 7)))
        ;
    USART2_DR = (uint8_t)c;
}

static void uart_puts(const char *s) {
    while (*s) uart_putc(*s++);
}

static void uart_put_temp(int val_x10) {
    char buf[8];
    if (val_x10 < 0) {
        uart_putc('-');
        val_x10 = -val_x10;
    }
    int whole = val_x10 / 10;
    int frac  = val_x10 % 10;
    buf[0]    = '0' + ((whole / 10) % 10);
    buf[1]    = '0' + (whole % 10);
    buf[2]    = '.';
    buf[3]    = '0' + frac;
    buf[4]    = '\0';
    uart_puts(buf);
}

static int str_eq(const char *a, const char *b) {
    while (*a && *b) {
        if (*a++ != *b++) return 0;
    }
    return (*a == '\0' && *b == '\0');
}

static int starts_with(const char *str, const char *prefix) {
    while (*prefix) {
        if (*str++ != *prefix++) return 0;
    }
    return 1;
}

static int parse_int(const char *s) {
    int res = 0;
    while (*s >= '0' && *s <= '9') {
        res = res * 10 + (*s - '0');
        s++;
    }
    return res;
}

static void handle_command(const char *cmd) {
    if (str_eq(cmd, "CMD:FAN_ON")) {
        fan_on = 1;
        uart_puts("{\"type\":\"ack\",\"fan\":\"ON\",\"temp\":");
        uart_put_temp(temp_x10);
        uart_puts("}\n");
    } else if (str_eq(cmd, "CMD:FAN_OFF")) {
        fan_on = 0;
        uart_puts("{\"type\":\"ack\",\"fan\":\"OFF\",\"temp\":");
        uart_put_temp(temp_x10);
        uart_puts("}\n");
    } else if (starts_with(cmd, "SET=")) {
        temp_x10 = parse_int(cmd + 4);
        uart_puts("{\"type\":\"ack\",\"temp\":");
        uart_put_temp(temp_x10);
        uart_puts("}\n");
    } else if (str_eq(cmd, "PING")) {
        uart_puts("{\"type\":\"ack\",\"msg\":\"PONG\"}\n");
    } else if (cmd[0] != '\0') {
        uart_puts("{\"type\":\"echo\",\"data\":\"");
        uart_puts(cmd);
        uart_puts("\"}\n");
    }
}

void Reset_Handler(void) {
    init_ram();

    RCC_AHB1ENR |= (1 << 0);
    RCC_APB1ENR |= (1 << 17);
    USART2_BRR = 0x008B;                          /* 115200 baud @ 16MHz HSI */
    USART2_CR1 = (1 << 13) | (1 << 3) | (1 << 2); /* UE | TE | RE */

    char     rx_buf[64];
    uint32_t rx_idx = 0;
    uint32_t tick   = 0;

    while (1) {
        /* 1. Non-blocking RX poll */
        if (USART2_SR & (1 << 5)) {
            char c = (char)(USART2_DR & 0xFF);
            if (c == '\n' || c == '\r') {
                if (rx_idx > 0) {
                    rx_buf[rx_idx] = '\0';
                    handle_command(rx_buf);
                    rx_idx = 0;
                }
            } else if (rx_idx < sizeof(rx_buf) - 1) {
                rx_buf[rx_idx++] = c;
            }
        }

        /* 2. Periodic thermal simulation & telemetry TX */
        if (++tick >= 600000) {
            tick = 0;

            if (fan_on) {
                temp_x10 -= 5; /* Cool down by 0.5 C per cycle */
                if (temp_x10 <= target_x10) {
                    temp_x10 = target_x10;
                    fan_on   = 0;
                    /* Notify SOLIS immediately when cooling completes */
                    uart_puts("{\"type\":\"status\",\"fan\":\"OFF\",\"reason\":\"cooled\",\"temp\":");
                    uart_put_temp(temp_x10);
                    uart_puts("}\n");
                }
            }

            uart_puts("{\"sensor\":\"stm32_fw\",\"temp\":");
            uart_put_temp(temp_x10);
            uart_puts(",\"fan\":\"");
            uart_puts(fan_on ? "ON" : "OFF");
            uart_puts("\"}\n");
        }
    }
}

__attribute__((section(".vectors"), used)) void (*const vectors[])(void) = {(void (*)(void))0x20020000, Reset_Handler};
