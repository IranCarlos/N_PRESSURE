/* Troca de sensor no boot (sensor_change.c) com a tabela de parametros real.
 * Compilado para o sensor NOVO; o "antigo" e' o outro modelo. */
#include "sensor_change.h"
#include "cal_manager.h"
#include "eeprom_storage_io.h"
#include "params.h"
#include "pressure_sensor_model.h"
#include "storage_task.h"
#include <stdio.h>
#include <string.h>

static int s_fail;
#define CHECK(c) do { if (!(c)) { printf("FALHA %s:%d: %s\n", __FILE__, __LINE__, #c); s_fail++; } } while (0)

#if PRESSURE_SENSOR_MODEL == PRESSURE_SENSOR_MPXV5100GP
#define OTHER_MODEL PRESSURE_SENSOR_MPXV7025DP
/* limites gravados com o 7025 */
#define OLD_PMAX 185.0f
#define OLD_SPMAX 180.0f
#define OLD_WARN 170.0f
#else
#define OTHER_MODEL PRESSURE_SENSOR_MPXV5100GP
/* com o 5100 gravado, valores que cabem tambem na faixa do 7025 */
#define OLD_PMAX 186.0f
#define OLD_SPMAX 175.0f
#define OLD_WARN 175.0f
#endif

/* --- EEPROM, cartao e log de mentira --- */
static uint8_t s_model_stored;
static uint32_t s_model;
static int s_params_saves, s_cal_saves, s_logs;
static char s_last_log[160];
static uint8_t s_sd;

uint8_t EEPROM_Storage_LoadSensorModel(uint32_t *model)
{
    if (!s_model_stored) { return 0u; }
    *model = s_model;
    return 1u;
}
uint8_t EEPROM_Storage_SaveSensorModel(uint32_t model) { s_model_stored = 1u; s_model = model; return 1u; }
uint8_t EEPROM_Storage_SaveParams(uint32_t *out_seq) { (void)out_seq; s_params_saves++; Params_MarkSaved(); return 1u; }
uint8_t EEPROM_Storage_SaveCal(const Cal_Record_t *rec) { (void)rec; s_cal_saves++; return 1u; }
StorageTask_Stats_t StorageTask_GetStats(void)
{
    StorageTask_Stats_t st;
    memset(&st, 0, sizeof(st));
    st.sd_mounted = s_sd;
    return st;
}
void CalManager_Log(uint8_t is_error, const char *code, const char *message)
{
    (void)is_error; (void)code;
    s_logs++;
    snprintf(s_last_log, sizeof(s_last_log), "%s", message);
}

static SystemConfig_t s_cfg;
static ControlCore_SafetyConfig_t s_safety;
static ControlCore_TuningConfig_t s_tuning;

static float get(uint16_t id) { return Params_Get((uint16_t)Params_IndexOf(id)); }

/* Como no firmware: Bind com os padroes de fabrica do sensor compilado e
 * depois os valores gravados (com o sensor antigo) por cima. */
static void boot_with_old_values(void)
{
    const Params_Targets_t t = { &s_cfg, &s_safety, &s_tuning };
    memset(&s_cfg, 0, sizeof(s_cfg));
    memset(&s_safety, 0, sizeof(s_safety));
    ControlCore_DefaultTuning(&s_tuning);
    s_cfg.pid.out_max = 40.0f;
    s_safety.p_max_abs_mmhg = PRESSURE_P_MAX_ABS_DEFAULT_MMHG;
    s_cfg.max_setpoint_mmhg = PRESSURE_SETPOINT_MAX_DEFAULT_MMHG;
    s_cfg.setpoint_warn_mmhg = PRESSURE_SETPOINT_WARN_DEFAULT_MMHG;
    s_cfg.cal_linearity_max_mmhg = 2.0f;
    s_cfg.cal_verify_ok_mmhg = 1.0f;
    s_cfg.cal_verify_fix_max_mmhg = 5.0f;
    Params_Bind(&t);
    /* "EEPROM": ordem que respeita setpoint_max < p_max_abs nos dois sentidos */
    if (OLD_PMAX < PRESSURE_P_MAX_ABS_DEFAULT_MMHG) {
        CHECK(Params_Set((uint16_t)Params_IndexOf(0x0702U), OLD_WARN) == PARAMS_OK);
        CHECK(Params_Set((uint16_t)Params_IndexOf(0x0701U), OLD_SPMAX) == PARAMS_OK);
        CHECK(Params_Set((uint16_t)Params_IndexOf(0x0501U), OLD_PMAX) == PARAMS_OK);
    } else {
        CHECK(Params_Set((uint16_t)Params_IndexOf(0x0501U), OLD_PMAX) == PARAMS_OK);
        CHECK(Params_Set((uint16_t)Params_IndexOf(0x0701U), OLD_SPMAX) == PARAMS_OK);
        CHECK(Params_Set((uint16_t)Params_IndexOf(0x0702U), OLD_WARN) == PARAMS_OK);
    }
    Params_MarkSaved();
    s_params_saves = s_cal_saves = s_logs = 0;
}

static void test_change_restores_limits_and_cal(void)
{
    Cal_Record_t cal;

    boot_with_old_values();
    memset(&cal, 0, sizeof(cal));
    cal.coeffs.scale = 1.3f; /* calibracao do sensor antigo */
    s_model_stored = 1u;
    s_model = OTHER_MODEL;
    CHECK(SensorChange_Check(&cal, 1u) == 1u);
    CHECK(get(0x0501U) == PRESSURE_P_MAX_ABS_DEFAULT_MMHG);
    CHECK(get(0x0701U) == PRESSURE_SETPOINT_MAX_DEFAULT_MMHG);
    CHECK(get(0x0702U) == PRESSURE_SETPOINT_WARN_DEFAULT_MMHG);
    CHECK(s_params_saves == 1);
    CHECK(s_cal_saves == 1);
    CHECK(cal.coeffs.scale == 1.0f);
    CHECK(s_model == (uint32_t)PRESSURE_SENSOR_MODEL);

    s_sd = 0u;
    SensorChange_PollLog();
    CHECK(s_logs == 0); /* espera o cartao */
    s_sd = 1u;
    SensorChange_PollLog();
    SensorChange_PollLog();
    CHECK(s_logs == 1);
    CHECK(strstr(s_last_log, PRESSURE_SENSOR_NAME) != NULL);

    /* proximo boot: nada muda */
    CHECK(SensorChange_Check(&cal, 1u) == 0u);
}

static void test_same_sensor_keeps_everything(void)
{
    Cal_Record_t cal;

    boot_with_old_values();
    memset(&cal, 0, sizeof(cal));
    cal.coeffs.scale = 1.3f;
    s_model_stored = 1u;
    s_model = (uint32_t)PRESSURE_SENSOR_MODEL;
    CHECK(SensorChange_Check(&cal, 1u) == 0u);
    CHECK(cal.coeffs.scale == 1.3f);
    CHECK(get(0x0701U) == OLD_SPMAX);
    CHECK(s_params_saves == 0 && s_cal_saves == 0);
}

static void test_unrecorded_model(void)
{
    Cal_Record_t cal;

    /* EEPROM nova: so' registra o modelo */
    boot_with_old_values();
    s_model_stored = 0u;
    memset(&cal, 0, sizeof(cal));
    cal.coeffs.scale = 1.3f;
    CHECK(SensorChange_Check(&cal, 0u) == 0u);
    CHECK(s_model_stored && (s_model == (uint32_t)PRESSURE_SENSOR_MODEL));
    CHECK(cal.coeffs.scale == 1.3f);

    /* dados gravados sem registro: foram feitos com o MPXV7025DP */
    boot_with_old_values();
    s_model_stored = 0u;
    CHECK(SensorChange_Check(&cal, 1u) ==
          ((PRESSURE_SENSOR_MODEL == PRESSURE_SENSOR_MPXV7025DP) ? 0u : 1u));
}

int main(void)
{
    test_change_restores_limits_and_cal();
    test_same_sensor_keeps_everything();
    test_unrecorded_model();
    printf(s_fail ? "sensor_change (%s): %d FALHA(S)\n" : "sensor_change (%s): OK\n", PRESSURE_SENSOR_NAME, s_fail);
    return s_fail != 0;
}
