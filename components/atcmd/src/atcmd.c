#include "atcmd/atcmd.h"

#include <assert.h>
#include <stddef.h>
#include <stdint.h>
#include <stdio.h>
#include <string.h>

#include "driver/uart.h"
#include "driver/uart_vfs.h"
#include "esp_check.h"
#include "esp_err.h"
#include "esp_log.h"
#include "freertos/FreeRTOS.h"
#include "freertos/projdefs.h"
#include "freertos/queue.h"
#include "freertos/task.h"
#include "hal/uart_types.h"
#include "portmacro.h"
#include "sdkconfig.h"
#include "soc/clk_tree_defs.h"

#define ATCMD_PORT CONFIG_ATCMD_UART_PORT

static const char* TAG = "atcmd";

static QueueHandle_t s_uart_queue;
static bool s_started;

/* ---------------- 行重组 ---------------- */
#define ATCMD_LINE_BUF CONFIG_ATCMD_LINE_MAX

static char s_line[ATCMD_LINE_BUF];
static size_t s_line_len;

/* 一行拼好后进入这里：第 5 步会换成真正的解析器 */
static void atcmd_on_line(const char *line)
{
    ESP_LOGI(TAG, "RX line: [%s]", line);
}

/* 逐字节状态机：不受数据分块方式影响 */
static void atcmd_feed(const uint8_t *data, size_t len)
{
    for (size_t i = 0; i < len; i++) {
        char c = (char)data[i];

        if (c == '\r' || c == '\n') {
            if (s_line_len == 0) {
                continue;                     /* 空行忽略：\r\n 会触发两次 */
            }
            s_line[s_line_len] = '\0';
            atcmd_on_line(s_line);
            s_line_len = 0;
        } else if (c == '\b' || (uint8_t)c == 0x7F) {
            if (s_line_len > 0) {
                s_line_len--;                 /* 退格 */
            }
        } else if (s_line_len < ATCMD_LINE_BUF - 1) {
            s_line[s_line_len++] = c;
        } else {
            s_line_len = 0;                   /* 超长：整行丢弃 */
        }
    }
}

static void atcmd_task(void *arg)
{
    (void)arg;

    uint8_t buf[128];
    uart_event_t ev;

    while (true) {
        if (xQueueReceive(s_uart_queue, &ev, pdMS_TO_TICKS(CONFIG_ATCMD_LINE_TIMEOUT_MS)) != pdTRUE) {
            /* 超时：没收到结束符的残行直接丢弃 */
            s_line_len = 0;
            continue;
        }

        if (ev.type == UART_DATA) {
            size_t remaining = ev.size;
            while (remaining > 0) {
                size_t chunk = (remaining < sizeof(buf)) ? remaining : sizeof(buf);
                int n = uart_read_bytes(ATCMD_PORT, buf, chunk, pdMS_TO_TICKS(100));
                if (n <= 0) {
                    break;
                }
                atcmd_feed(buf, (size_t)n);
                remaining -= (size_t)n;
            }
        } else if (ev.type == UART_FIFO_OVF || ev.type == UART_BUFFER_FULL) {
            uart_flush_input(ATCMD_PORT);
            xQueueReset(s_uart_queue);
            s_line_len = 0;                        /* ← 溢出后丢弃半行，否则污染下一条 */
            ESP_LOGW(TAG, "uart overflow, flushed");
        }
    }
}

static esp_err_t atcmd_uart_init(void) {
    const uart_config_t cfg = {.baud_rate = CONFIG_ATCMD_BAUD,
                               .data_bits = UART_DATA_8_BITS,
                               .parity = UART_PARITY_DISABLE,
                               .stop_bits = UART_STOP_BITS_1,
                               .flow_ctrl = UART_HW_FLOWCTRL_DISABLE,
                               .source_clk = UART_SCLK_DEFAULT};
    /* 让 ROM 直写路径上正在发送的字节排空，再接管 UART */
    fflush(stdout);
    vTaskDelay(pdMS_TO_TICKS(30));
    /* 装驱动 -> 配参数 ->配引脚 */
    ESP_RETURN_ON_ERROR(uart_driver_install(ATCMD_PORT, CONFIG_ATCMD_RX_BUF_SIZE, 0, 20, &s_uart_queue, 0), TAG,
                        "uart_driver_install failed");
    ESP_RETURN_ON_ERROR(uart_param_config(ATCMD_PORT, &cfg), TAG, "uart_param_config failed");

    int tx = (CONFIG_ATCMD_TX_GPIO >= 0) ? CONFIG_ATCMD_TX_GPIO : UART_PIN_NO_CHANGE;
    int rx = (CONFIG_ATCMD_RX_GPIO >= 0) ? CONFIG_ATCMD_RX_GPIO : UART_PIN_NO_CHANGE;

    if (tx != UART_PIN_NO_CHANGE || rx != UART_PIN_NO_CHANGE) {
        ESP_RETURN_ON_ERROR(uart_set_pin(ATCMD_PORT, tx, rx, UART_PIN_NO_CHANGE, UART_PIN_NO_CHANGE), TAG,"uart_set_pin failed");
    }

    /* AT就是console时，把stdio也切到UART驱动 */
#if defined(CONFIG_ESP_CONSOLE_UART)
    if (ATCMD_PORT == CONFIG_ESP_CONSOLE_UART_NUM) {
        uart_vfs_dev_use_driver(ATCMD_PORT);
    }
#endif

    s_line_len = 0;

    return ESP_OK;
}

esp_err_t atcmd_start(void) {
    if (s_started) {
        return ESP_OK;
    }

    ESP_RETURN_ON_ERROR(atcmd_uart_init(), TAG, "uart init failed");

    BaseType_t ret = xTaskCreate(atcmd_task, "atcmd", CONFIG_ATCMD_TASK_STACK, NULL, CONFIG_ATCMD_TASK_PRIO, NULL);
    if (ret != pdPASS) {
        return ESP_ERR_NO_MEM;
    }

    s_started = true;
    ESP_LOGI(TAG, "loopback ready on UART%d @ %d bps",ATCMD_PORT,CONFIG_ATCMD_BAUD);
    return ESP_OK;
}
