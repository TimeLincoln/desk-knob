// Flash can't be read or written by a task whose stack is in the slower memory (that memory is off meanwhile). Such a task's calls to the
// settings store are done for it by a small task with a fast stack.
#include <functional>
#include <freertos/FreeRTOS.h>
#include <freertos/task.h>
#include <freertos/queue.h>
#include <esp_memory_utils.h>
#include <nvs.h>
struct Job { std::function<esp_err_t()> run; esp_err_t result; TaskHandle_t from; };
static QueueHandle_t jobs;
volatile uint32_t farJobs = 0, farStackLeft = 0;
static void worker(void *) {
  Job *j;
  for (;;) if (xQueueReceive(jobs, &j, portMAX_DELAY)) { j->result = j->run(); farJobs++; farStackLeft = uxTaskGetStackHighWaterMark(nullptr); TaskHandle_t t = j->from; xSemaphoreGive((SemaphoreHandle_t)t); }
}
void farBegin() { jobs = xQueueCreate(4, sizeof(Job *)); xTaskCreate(worker, "nvsfar", 3072, nullptr, 8, nullptr); }
static esp_err_t go(std::function<esp_err_t()> f) {
  int here;
  if (!esp_ptr_external_ram(&here)) return f();
  StaticSemaphore_t *mem = (StaticSemaphore_t *)heap_caps_malloc(sizeof(StaticSemaphore_t), MALLOC_CAP_INTERNAL);
  SemaphoreHandle_t done = xSemaphoreCreateBinaryStatic(mem);
  Job j{f, ESP_FAIL, (TaskHandle_t)done}, *p = &j;
  xQueueSend(jobs, &p, portMAX_DELAY);
  xSemaphoreTake(done, portMAX_DELAY);
  vSemaphoreDelete(done);
  free(mem);
  return j.result;
}
#define FAR(name, params, args) extern "C" esp_err_t __real_##name params; extern "C" esp_err_t __wrap_##name params { return go([=] { return __real_##name args; }); }
FAR(nvs_open, (const char *n, nvs_open_mode_t m, nvs_handle_t *h), (n, m, h))
FAR(nvs_commit, (nvs_handle_t h), (h))
FAR(nvs_erase_all, (nvs_handle_t h), (h))
FAR(nvs_get_blob, (nvs_handle_t h, const char *k, void *v, size_t *l), (h, k, v, l))
FAR(nvs_set_blob, (nvs_handle_t h, const char *k, const void *v, size_t l), (h, k, v, l))
FAR(nvs_get_str, (nvs_handle_t h, const char *k, char *v, size_t *l), (h, k, v, l))
FAR(nvs_set_str, (nvs_handle_t h, const char *k, const char *v), (h, k, v))
FAR(nvs_get_u64, (nvs_handle_t h, const char *k, uint64_t *v), (h, k, v))
FAR(nvs_set_u64, (nvs_handle_t h, const char *k, uint64_t v), (h, k, v))
