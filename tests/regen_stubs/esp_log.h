#pragma once
void regen_test_log(const char*,...) __attribute__((format(printf,1,2)));
#define ESP_LOGI(tag,...) ((void)(tag),regen_test_log(__VA_ARGS__))
#define ESP_LOGE(tag,...) ((void)(tag),regen_test_log(__VA_ARGS__))
#define ESP_LOGW(tag,...) ((void)(tag),regen_test_log(__VA_ARGS__))
