#include "atcmd/atcmd.h"

#include <stdarg.h>
#include <stddef.h>
#include <stdint.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <strings.h>

#include "driver/uart.h"
#include "driver/uart_vfs.h"
#include "esp_app_desc.h"
#include "esp_check.h"
#include "esp_chip_info.h"
#include "esp_err.h"
#include "esp_flash.h"
#include "esp_heap_caps.h"
#include "esp_log.h"
#include "freertos/FreeRTOS.h"
#include "freertos/queue.h"
#include "freertos/task.h"
#include "freertos/semphr.h"
#include "sdkconfig.h"

#define ATCMD_PORT CONFIG_ATCMD_UART_PORT

#define ATCMD_MAX_CMD 32
#define ATCMD_MAX_ARGC 8

static const char* TAG = "atcmd";

static QueueHandle_t s_uart_queue;
static bool s_started;
static SemaphoreHandle_t s_tx_lock;

static const atcmd_cmd_t* s_cmds[ATCMD_MAX_CMD];
static size_t s_cmd_count;

/* ---------------- 行重组 ---------------- */
#define ATCMD_LINE_BUF CONFIG_ATCMD_LINE_MAX

static char s_line[ATCMD_LINE_BUF];
static size_t s_line_len;

/*输出*/
static void atcmd_write_raw(const char* data, size_t len) { uart_write_bytes(ATCMD_PORT, data, len); }
/*整段加锁*/
static void atcmd_write_line(const char* buf, size_t n) {
    xSemaphoreTake(s_tx_lock, portMAX_DELAY);
    atcmd_write_raw("\r\n", 2);
    atcmd_write_raw(buf, n);
    atcmd_write_raw("\r\n", 2);
    xSemaphoreGive(s_tx_lock);
}
void atcmd_reply_ok(void) { atcmd_write_line("OK", 2); }
void atcmd_reply_error(void) { atcmd_write_line("ERROR", 5); }

static void atcmd_vreply(const char* fmt, va_list ap) {
    char buf[ATCMD_LINE_BUF];
    int n = vsnprintf(buf, sizeof(buf), fmt, ap);
    if (n <= 0) {
        return;
    }
    if (n >= (int)sizeof(buf)) {
        n = (int)sizeof(buf) - 1;
    }
    atcmd_write_line(buf, (size_t)n);
}
void atcmd_reply(const char* fmt, ...) {
    va_list ap;
    va_start(ap, fmt);
    atcmd_vreply(fmt, ap);
    va_end(ap);
}
/*异步上报*/
void atcmd_urc(const char* fmt, ...) {
    va_list ap;
    va_start(ap, fmt);
    atcmd_vreply(fmt, ap);
    va_end(ap);
}

/* 命令表 */
esp_err_t atcmd_register(const atcmd_cmd_t* cmd) {
    if (cmd == nullptr || cmd->name == nullptr || cmd->handler == nullptr) {
        return ESP_ERR_INVALID_ARG;
    }
    if (s_cmd_count >= ATCMD_MAX_CMD) {
        return ESP_ERR_NO_MEM;
    }
    for (size_t i = 0; i < s_cmd_count; i++) {
        if (strcasecmp(s_cmds[i]->name, cmd->name) == 0) {
            ESP_LOGE(TAG, "duplicate command:%s", cmd->name);
            return ESP_ERR_INVALID_STATE;
        }
    }

    s_cmds[s_cmd_count++] = cmd;
    return ESP_OK;
}

static const atcmd_cmd_t* atcmd_find(const char* name) {
    for (size_t i = 0; i < s_cmd_count; i++) {
        if (strcasecmp(s_cmds[i]->name, name) == 0) {
            return s_cmds[i];
        }
    }
    return nullptr;
}

/* 按 , 切分参数，支持 "..."、\"、\\、""；返回参数个数，格式错返回 -1 */
static int atcmd_split(char* params, char* argv[], int max) {
    int argc = 0;
    char* p = params;

    while (*p != '\0') {
        while (*p == ' ') {
            p++;
        }
        if (*p == '\0') {
            break;
        }
        if (argc >= max) {
            return -1;
        }

        char* out = p;
        argv[argc++] = out;

        if (*p == '"') { /* 引号包裹的参数 */
            p++;
            while (*p != '\0' && *p != '"') {
                if (*p == '\\' && p[1] != '\0') {
                    p++; /* 转义：跳过反斜杠，取下一个字符 */
                }
                *out++ = *p++;
            }
            if (*p != '"') {
                return -1; /* 未闭合引号 */
            }
            p++;
            if (*p != '\0' && *p != ',') {
                return -1; /* 引号后面只能是逗号或结束 */
            }
            *out = '\0';
            if (*p == ',') {
                p++;
            }
        } else { /* 普通参数 */
            while (*p != '\0' && *p != ',') {
                *out++ = *p++;
            }
            char sep = *p; /* 先记住分隔符，再写 '\0' */
            *out = '\0';
            if (sep == ',') {
                p++;
            }
        }
    }
    return argc;
}

/* 内置命令 */
static esp_err_t cmd_gmr(atcmd_mode_t mode, int argc, char* argv[]) {
    (void)argc;
    (void)argv;
    if (mode != ATCMD_MODE_EXEC) {
        return ESP_ERR_INVALID_ARG;
    }
    const esp_app_desc_t* desc = esp_app_get_description();
    atcmd_reply("+GMR: PROJ=%s", desc->project_name);
    atcmd_reply("+GMR: VER=%s", desc->version);
    atcmd_reply("+GMR: IDF=%s", desc->idf_ver);
    return ESP_OK;
}

static esp_err_t cmd_info(atcmd_mode_t mode, int argc, char* argv[]) {
    (void)argc;
    (void)argv;
    if (mode != ATCMD_MODE_QUERY) {
        return ESP_ERR_INVALID_ARG;
    }
    esp_chip_info_t chip;
    esp_chip_info(&chip);

    uint32_t flash_size = 0;
    esp_flash_get_size(nullptr, &flash_size);

    atcmd_reply("+INFO: CHIP_REV=v%d.%d CORES=%d", (int)(chip.revision / 100), (int)(chip.revision % 100), chip.cores);
    atcmd_reply("+INFO: FLASH=%uMB", (unsigned)(flash_size / (1024 * 1024)));
    atcmd_reply("+INFO: HEAP_INT=%u", (unsigned)heap_caps_get_free_size(MALLOC_CAP_INTERNAL));
    atcmd_reply("+INFO: HEAP_PSRAM=%u", (unsigned)heap_caps_get_free_size(MALLOC_CAP_SPIRAM));
    return ESP_OK;
}

static esp_err_t cmd_log(atcmd_mode_t mode, int argc, char* argv[]) {
    if (mode == ATCMD_MODE_QUERY) {
        atcmd_reply("+LOG: %d", (int)esp_log_level_get("*"));
        return ESP_OK;
    }
    if (mode == ATCMD_MODE_SET && argc == 1) {
        int level = atoi(argv[0]);
        if (level < 0 || level > 5) {
            return ESP_ERR_INVALID_ARG;
        }
        esp_log_level_set("*", (esp_log_level_t)level);
        return ESP_OK;
    }
    return ESP_ERR_INVALID_ARG;
}

static esp_err_t cmd_help(atcmd_mode_t mode, int argc, char* argv[]) {
    (void)mode;
    (void)argc;
    (void)argv;
    for (size_t i = 0; i < s_cmd_count; i++) {
        atcmd_reply("+HELP: AT%s - %s", s_cmds[i]->name, (s_cmds[i]->help != nullptr) ? s_cmds[i]->help : "");
    }
    return ESP_OK;
}

static const atcmd_cmd_t s_builtin[] = {
    {"+GMR", cmd_gmr, "查询固件版本"},
    {"+INFO", cmd_info, "查询芯片/Flash/内存: AT+INFO?"},
    {"+LOG", cmd_log, "设置日志等级: AT+LOG=<0-5>, 查询: AT+LOG?"},
    {"+HELP", cmd_help, "列出全部命令: AT+HELP?"},
};

/* 解析与分发 */
static void atcmd_on_line(char* line) {
    // ESP_LOGI(TAG, "RX line: [%s]", line);
    char* p = line;
    while (*p == ' ' || *p == '\t') {
        p++;
    }

    if (strncasecmp(p, "AT", 2) != 0) {
        atcmd_reply_error();
        return;
    }

    p += 2;
    while (*p == ' ') {
        p++;
    }

    if (*p == '\0') {
        atcmd_reply_ok();
        return;
    }

    if (*p != '+' && *p != '*') {
        atcmd_reply_error();
        return;
    }

    char* name = p;
    char* q = p;
    while (*q != '\0' && *q != '=' && *q != '?') {
        q++;
    }
    char sep = *q;
    *q = '\0';

    atcmd_mode_t mode = ATCMD_MODE_EXEC;
    char* params = nullptr;

    if (sep == '=') {
        params = q + 1;
        size_t len = strlen(params);
        while (len > 0 && (params[len - 1] == ' ' || params[len - 1] == '\t')) {
            params[--len] = '\0';
        }
        if (strcmp(params, "?") == 0) {
            mode = ATCMD_MODE_TEST;
            params = nullptr;
        } else {
            mode = ATCMD_MODE_SET;
        }
    } else if (sep == '?') {
        mode = ATCMD_MODE_QUERY;
    }
    /* 参数 只有SET模式下才有参数 */
    char* argv[ATCMD_MAX_ARGC] = {0};
    int argc = 0;
    if (mode == ATCMD_MODE_SET) {
        argc = atcmd_split(params, argv, ATCMD_MAX_ARGC);
        if (argc < 0) {
            atcmd_reply_error();
            return;
        }
    }

    const atcmd_cmd_t* cmd = atcmd_find(name);
    if (cmd == nullptr) {
        atcmd_reply_error();
        return;
    }

    esp_err_t err = cmd->handler(mode, argc, argv);
    if (err == ESP_OK) {
        atcmd_reply_ok();
        return;
    } else {
        atcmd_reply_error();
    }
}

/* 逐字节状态机：不受数据分块方式影响 */
static void atcmd_feed(const uint8_t* data, size_t len) {
    for (size_t i = 0; i < len; i++) {
        char c = (char)data[i];

        if (c == '\r' || c == '\n') {
            if (s_line_len == 0) {
                continue; /* 空行忽略：\r\n 会触发两次 */
            }
            s_line[s_line_len] = '\0';
            // ESP_LOGW(TAG, "line=[%s]", s_line);
            atcmd_on_line(s_line);
            s_line_len = 0;
        } else if (c == '\b' || (uint8_t)c == 0x7F) {
            if (s_line_len > 0) {
                s_line_len--; /* 退格 */
            }
        } else if (s_line_len < ATCMD_LINE_BUF - 1) {
            s_line[s_line_len++] = c;
        } else {
            s_line_len = 0; /* 超长：整行丢弃 */
        }
    }
}

static void atcmd_task(void* arg) {
    (void)arg;

    uint8_t buf[128];
    uart_event_t ev;

    while (true) {
        if (xQueueReceive(s_uart_queue, &ev, pdMS_TO_TICKS(CONFIG_ATCMD_LINE_TIMEOUT_MS)) != pdTRUE) {
            /* 超时：没收到结束符的残行直接丢弃 */
            s_line_len = 0;
            continue;
        }
        // ESP_LOGW(TAG, "ev type=%d size=%u", (int)ev.type, (unsigned)ev.size);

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
            s_line_len = 0; /* ← 溢出后丢弃半行，否则污染下一条 */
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
        ESP_RETURN_ON_ERROR(uart_set_pin(ATCMD_PORT, tx, rx, UART_PIN_NO_CHANGE, UART_PIN_NO_CHANGE), TAG,
                            "uart_set_pin failed");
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

    if (s_tx_lock == NULL) {
        s_tx_lock = xSemaphoreCreateMutex();
        if (s_tx_lock == NULL) {
            return ESP_ERR_NO_MEM;
        }
    }

    ESP_RETURN_ON_ERROR(atcmd_uart_init(), TAG, "uart init failed");

    for (size_t i = 0; i < sizeof(s_builtin) / sizeof(s_builtin[0]); i++) {
        atcmd_register(&s_builtin[i]);
    }

    BaseType_t ret = xTaskCreate(atcmd_task, "atcmd", CONFIG_ATCMD_TASK_STACK, nullptr, CONFIG_ATCMD_TASK_PRIO, NULL);
    if (ret != pdPASS) {
        return ESP_ERR_NO_MEM;
    }

    s_started = true;
    ESP_LOGI(TAG, "AT channel ready on UART%d @ %d bps", ATCMD_PORT, CONFIG_ATCMD_BAUD);
    return ESP_OK;
}
