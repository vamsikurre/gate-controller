#include <stdlib.h>
#include "esp_adc/adc_cali.h"
#include "esp_adc/adc_cali_scheme.h"
#include "esp_adc/adc_oneshot.h"
#include "esp_log.h"
#include "board.h"
#include "batt.h"

#define BATT_CHANNEL ADC_CHANNEL_3   /* GPIO4 on ESP32-S3 */
/* ponytail: no per-board correction yet; add a fixed mV offset here if the
 * bench check against a multimeter is off by more than 100 mV. */
#define BATT_CORRECTION_MV 0

static int cmp_int(const void *a, const void *b)
{
    return *(const int *)a - *(const int *)b;
}

uint32_t batt_mv(void)
{
    adc_oneshot_unit_handle_t unit;
    adc_oneshot_unit_init_cfg_t ucfg = { .unit_id = ADC_UNIT_1 };
    if (adc_oneshot_new_unit(&ucfg, &unit) != ESP_OK) return 0;
    adc_oneshot_chan_cfg_t ccfg = { .atten = ADC_ATTEN_DB_12, .bitwidth = ADC_BITWIDTH_DEFAULT };
    adc_oneshot_config_channel(unit, BATT_CHANNEL, &ccfg);

    adc_cali_handle_t cali = NULL;
    adc_cali_curve_fitting_config_t cal = {
        .unit_id = ADC_UNIT_1, .chan = BATT_CHANNEL, .atten = ADC_ATTEN_DB_12, .bitwidth = ADC_BITWIDTH_DEFAULT,
    };
    adc_cali_create_scheme_curve_fitting(&cal, &cali);

    int mv[5] = {0};
    for (int i = 0; i < 5; i++) {
        int raw = 0;
        adc_oneshot_read(unit, BATT_CHANNEL, &raw);
        if (!cali || adc_cali_raw_to_voltage(cali, raw, &mv[i]) != ESP_OK) mv[i] = raw * 3100 / 4095;
    }
    if (cali) adc_cali_delete_scheme_curve_fitting(cali);
    adc_oneshot_del_unit(unit);

    qsort(mv, 5, sizeof mv[0], cmp_int);
    int v = mv[2] * 2 + BATT_CORRECTION_MV;
    return v > 0 ? (uint32_t)v : 0;
}
