/*
 * Name: Iran Sousa
 * Company: Dynaminds Electronics
 * Contact: dynamindelectronics@gmail.com
 * Created: 2026-12-06
 */
#include "sensor_change.h"
#include "cal_manager.h"
#include "eeprom_storage_io.h"
#include "params.h"
#include "pressure_sensor_model.h"
#include "storage_task.h"
#include <stdio.h>

/* Ordem importa: p_max_abs sobe antes do setpoint maximo (coerencia
 * setpoint_max < p_max_abs em Params_Set) e desce depois dele. */
static const uint16_t k_up_order[] = { 0x0501U, 0x0701U, 0x0702U };
static const uint16_t k_down_order[] = { 0x0702U, 0x0701U, 0x0501U };
#define SENSOR_LIMIT_COUNT (sizeof(k_up_order) / sizeof(k_up_order[0]))

static uint32_t s_old_model;
static uint8_t s_log_pending;
static uint8_t s_save_failed;

static const char *model_name(uint32_t model)
{
    if (model == (uint32_t)PRESSURE_SENSOR_MPXV7025DP) { return "MPXV7025DP"; }
    if (model == (uint32_t)PRESSURE_SENSOR_MPXV5100GP) { return "MPXV5100GP"; }
    return "desconhecido";
}

static void restore_sensor_limits(void)
{
    const uint16_t *order;
    uint32_t i;
    int32_t idx;

    /* Sobe ou desce conforme o p_max_abs novo, para nunca violar a coerencia. */
    idx = Params_IndexOf(0x0501U);
    order = ((idx >= 0) && (Params_GetDefault((uint16_t)idx) >= Params_Get((uint16_t)idx))) ? k_up_order
                                                                                            : k_down_order;
    for (i = 0u; i < SENSOR_LIMIT_COUNT; i++) {
        idx = Params_IndexOf(order[i]);
        if (idx >= 0) {
            (void)Params_Set((uint16_t)idx, Params_GetDefault((uint16_t)idx));
        }
    }
}

uint8_t SensorChange_Check(Cal_Record_t *cal, uint8_t had_saved)
{
    uint32_t stored = 0u;
    const uint32_t current = (uint32_t)PRESSURE_SENSOR_MODEL;

    if (EEPROM_Storage_LoadSensorModel(&stored) == 0u) {
        if (had_saved == 0u) {
            /* EEPROM nova: tudo ja' e' de fabrica para este sensor. */
            (void)EEPROM_Storage_SaveSensorModel(current);
            return 0u;
        }
        stored = (uint32_t)PRESSURE_SENSOR_MPXV7025DP;
    }
    if (stored == current) {
        return 0u;
    }

    restore_sensor_limits();
    if (Params_IsDirty() != 0u) {
        if (EEPROM_Storage_SaveParams(NULL) == 0u) {
            s_save_failed = 1u;
        }
    }
    if (cal != NULL) {
        Cal_RecordFactory(cal);
        if (EEPROM_Storage_SaveCal(cal) == 0u) {
            s_save_failed = 1u;
        }
    }
    /* So' grava o modelo novo se o resto foi gravado: senao repete no proximo boot. */
    if ((s_save_failed == 0u) && (EEPROM_Storage_SaveSensorModel(current) == 0u)) {
        s_save_failed = 1u;
    }
    s_old_model = stored;
    s_log_pending = 1u;
    return 1u;
}

void SensorChange_PollLog(void)
{
    char msg[112];

    if ((s_log_pending == 0u) || (StorageTask_GetStats().sd_mounted == 0u)) {
        return;
    }
    s_log_pending = 0u;
    /* O log corta a mensagem em ~64 caracteres. */
    (void)snprintf(msg, sizeof(msg), "Sensor %s->%s: %s", model_name(s_old_model), PRESSURE_SENSOR_NAME,
                   (s_save_failed != 0u) ? "FALHA ao gravar EEPROM" : "cal. de fabrica, limites padrao");
    CalManager_Log(s_save_failed, "SENS", msg);
}
