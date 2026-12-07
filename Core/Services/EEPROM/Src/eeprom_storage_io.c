/*
 * Name: Iran Sousa
 * Company: Dynaminds Electronics
 * Contact: dynamindelectronics@gmail.com
 * Created: 2026-07-24
 * Modified: 2026-08-03
 */

#include "eeprom_storage_io.h"

#include <string.h>

#include "eeprom.h"
#include "eeprom_port_stm32_hal.h"
#include "params.h"
#include "pressure_sensor_model.h"

static EEPROM_Handle_t s_eeprom;
static uint8_t s_ready = 0u;

#define EEPROM_TRY_OK(expr) do { if ((expr) != EEPROM_OK) return 0u; } while (0)

static uint32_t crc32_seed(void)
{
    return 0xFFFFFFFFu;
}

static uint32_t crc32_update(uint32_t crc, const void *data, uint32_t len)
{
    const uint8_t *p = (const uint8_t *)data;
    uint32_t i;
    uint8_t bit;

    for (i = 0u; i < len; i++) {
        crc ^= p[i];
        for (bit = 0u; bit < 8u; bit++) {
            if ((crc & 1u) != 0u) {
                crc = (crc >> 1u) ^ 0xEDB88320u;
            } else {
                crc >>= 1u;
            }
        }
    }

    return crc;
}

static uint32_t crc32_finish(uint32_t crc)
{
    return ~crc;
}

static uint32_t eeprom_cfg_crc32(const SystemConfig_t *cfg)
{
    uint32_t crc;
    uint8_t unit;

    if (cfg == NULL) {
        return 0u;
    }

    crc = crc32_seed();

    crc = crc32_update(crc, &cfg->pid.kp, (uint32_t)sizeof(cfg->pid.kp));
    crc = crc32_update(crc, &cfg->pid.ki, (uint32_t)sizeof(cfg->pid.ki));
    crc = crc32_update(crc, &cfg->pid.kd, (uint32_t)sizeof(cfg->pid.kd));
    crc = crc32_update(crc, &cfg->pid.ff, (uint32_t)sizeof(cfg->pid.ff));
    crc = crc32_update(crc, &cfg->pid.out_min, (uint32_t)sizeof(cfg->pid.out_min));
    crc = crc32_update(crc, &cfg->pid.out_max, (uint32_t)sizeof(cfg->pid.out_max));
    crc = crc32_update(crc, &cfg->pid.i_min, (uint32_t)sizeof(cfg->pid.i_min));
    crc = crc32_update(crc, &cfg->pid.i_max, (uint32_t)sizeof(cfg->pid.i_max));
    crc = crc32_update(crc, &cfg->pid.sample_time_ms, (uint32_t)sizeof(cfg->pid.sample_time_ms));

    crc = crc32_update(crc, &cfg->sensor_cal.offset_kpa, (uint32_t)sizeof(cfg->sensor_cal.offset_kpa));
    crc = crc32_update(crc, &cfg->sensor_cal.scale, (uint32_t)sizeof(cfg->sensor_cal.scale));

    unit = (uint8_t)cfg->unit;
    crc = crc32_update(crc, &unit, (uint32_t)sizeof(unit));

    crc = crc32_update(crc, &cfg->max_setpoint_mmhg, (uint32_t)sizeof(cfg->max_setpoint_mmhg));
    crc = crc32_update(crc, &cfg->current_setpoint_mmhg, (uint32_t)sizeof(cfg->current_setpoint_mmhg));
    crc = crc32_update(crc, &cfg->stabilization.band_mmhg, (uint32_t)sizeof(cfg->stabilization.band_mmhg));
    crc = crc32_update(crc, &cfg->stabilization.time_ms, (uint32_t)sizeof(cfg->stabilization.time_ms));

    crc = crc32_update(crc, &cfg->leak_test.target_mmhg, (uint32_t)sizeof(cfg->leak_test.target_mmhg));
    crc = crc32_update(crc, &cfg->leak_test.hold_time_ms, (uint32_t)sizeof(cfg->leak_test.hold_time_ms));
    crc = crc32_update(crc, &cfg->leak_test.max_drop_mmhg, (uint32_t)sizeof(cfg->leak_test.max_drop_mmhg));
    crc = crc32_update(crc, &cfg->leak_test.reach_timeout_ms, (uint32_t)sizeof(cfg->leak_test.reach_timeout_ms));

    return crc32_finish(crc);
}

uint8_t EEPROM_Storage_Init(I2C_HandleTypeDef *hi2c, uint8_t addr_pins)
{
    if (EEPROM_HAL_Init(&s_eeprom, hi2c, addr_pins) != EEPROM_OK) {
        s_ready = 0u;
        return 0u;
    }

    s_ready = 1u;
    return 1u;
}

void EEPROM_Storage_LoadDefaults(SystemConfig_t *cfg)
{
    if (cfg == NULL) {
        return;
    }

    cfg->magic = EEPROM_STORAGE_MAGIC_VALUE;
    cfg->layout_version = EEPROM_STORAGE_LAYOUT_VERSION;
    cfg->crc32 = 0u;

    /* Ganhos de partida (Fase 3, simulados — ver Docs/dev/sim-report.md).
     * Os valores antigos (kp=2.5 ki=0.25 i_max=300) nunca foram testados em
     * lugar nenhum (Control_Loop e' o ramo morto atras de APP_MODE_BRINGUP)
     * e produziram ~60 mmHg de overshoot e nenhuma estabilizacao no
     * simulador — o anti-windup (i_max=300, 30% da escala de saida) era
     * grande demais e deixava a bomba empurrando muito alem do alvo. Os
     * valores abaixo sao o ponto de partida validado SO' no simulador;
     * ainda precisam de ajuste fino na bancada (Fase 4) com T_lag e vazao
     * de valvula medidos de verdade. */
    cfg->pid.kp = 0.8f;
    cfg->pid.ki = 0.015f;
    /* kd ZERADO (2026-10, achado de bancada apos corrigir out_max abaixo):
     * com a saida do PID finalmente tendo potencia de verdade perto do
     * setpoint (antes era ~2%, nao fazia nada), o termo derivativo passou
     * a dominar o ruido — derivative=(erro-erro_anterior)/dt_s com dt_s=
     * 0.001s (1ms) amplifica qualquer ondulacao entre amostras por 1000x
     * antes de multiplicar por kd. Esta bomba e' de embolo (pulsos
     * discretos, ja documentado em control_loop.c — "a pressao oscila a
     * cada curso do embolo"), entao SEMPRE tem ondulacao amostra-a-amostra
     * perto do setpoint; o d_term alternava de sinal a cada pulso,
     * cruzando repetidamente CONTROL_CORE_CONTROL_BAND_MMHG (0.5 mmHg,
     * control_core.c) e disparando a valvula de alivio em rajadas
     * ("valvulas ficam loucas perto do setpoint"). kd=0 e' o experimento
     * mais conservador pra' isolar a causa (remove autuacao, nao adiciona
     * nenhuma) — se resolver, um PI puro (sem D) pode ser simplesmente o
     * que faz sentido pra' esta bomba; se nao resolver sozinho, o proximo
     * suspeito e' CONTROL_CORE_CONTROL_BAND_MMHG estar apertado demais pro
     * ruido real do sensor+ondulacao da bomba, nao so' o D. Ainda
     * nao bench-verificado — proxima bancada confirma com
     * g_control_pid_diag (d_term_kpa/error_mmhg/relief_active). */
    cfg->pid.kd = 0.0f;
    cfg->pid.ff = 1.5f;
    cfg->pid.out_min = 0.0f;
    /* out_max CORRIGIDO (2026-10, achado de bancada via g_control_pid_diag):
     * era 1000.0f — placeholder do simulador, nunca bench-verificado (ver
     * comentario acima). Todos os termos do PID sao calculados em kPa
     * (ff_term=ff*setpoint_kpa, p_term=kp*erro_kpa, i_min/i_max=+-8 ja'
     * estao em kPa) — a SOMA (output_kpa) fica tipicamente entre ~20 e
     * ~45 kPa (setpoint ate' 300 mmHg=40 kPa, ff=1.5x isso sozinho). Com
     * out_max=1000, pump_power=output/out_max nunca passava de ~0.02-0.05
     * (medido: output_kpa=22.3 -> pump_power_pid=0.0223) — o PID ficava
     * praticamente inerte, so' o piso de partida (CONTROL_CORE_PUMP_MIN_
     * EFFECTIVE=0.30, control_core.c) dava alguma potencia real, e so'
     * enquanto error_mmhg>banda; perto do setpoint o piso parava de valer
     * e a bomba caia pros ~2% "de verdade" do PID — exatamente o
     * comportamento reportado na bancada ("so' atua perto do setpoint,
     * diminuindo ainda mais a potencia"). 40.0f faz o PID saturar em 100%
     * de saida com erro grande (~40-45 kPa de output_kpa tipico longe do
     * alvo) e reduzir suavemente ao se aproximar — ainda e' so' um ponto de
     * partida calculado, nao bench-verificado; ajustar junto com kp/ki/kd/
     * ff na proxima bancada observando g_control_pid_diag. */
    cfg->pid.out_max = 40.0f;
    cfg->pid.i_min = -8.0f;
    cfg->pid.i_max = 8.0f;
    cfg->pid.sample_time_ms = 1u;

    cfg->sensor_cal.offset_kpa = 0.0f;
    cfg->sensor_cal.scale = 1.0f;
    cfg->unit = SYS_PRESSURE_UNIT_MMHG;

    /* Dependem do sensor (pressure_sensor_model.h): MPXV7025DP satura em
     * ~187,5 mmHg -> 180 com alerta acima de 170 (decisao do usuario,
     * 2026-10-22); MPXV5100GP -> 300, sem alerta (decisao 2026-11-16). */
    cfg->max_setpoint_mmhg = PRESSURE_SETPOINT_MAX_DEFAULT_MMHG;
    cfg->setpoint_warn_mmhg = PRESSURE_SETPOINT_WARN_DEFAULT_MMHG;

    /* Fase 7.8 - valores iniciais, a confirmar em bancada com o manometro
     * de referencia (ver Docs/dev/00-auditoria.md). */
    cfg->cal_linearity_max_mmhg = 2.0f;
    cfg->cal_verify_ok_mmhg = 1.0f;
    cfg->cal_verify_fix_max_mmhg = 5.0f;
    cfg->current_setpoint_mmhg = 100.0f; /* padrao pedido pelo usuario (2026-10-17) */
    /* 3.0 mmHg (nao mais 2.0): a saida de STABILIZED usa o DOBRO desta banda
     * como histerese (ver handle_stabilized em control_core.c) para nao
     * voltar a inflar por causa so' da inercia residual da bomba logo apos
     * zerar a potencia — achado do simulador, ver sim-report.md item 6. */
    cfg->stabilization.band_mmhg = 3.0f;
    cfg->stabilization.time_ms = 1000u;

    cfg->leak_test.target_mmhg = 100.0f;
    cfg->leak_test.hold_time_ms = 10000u;
    cfg->leak_test.max_drop_mmhg = 8.0f;
    cfg->leak_test.reach_timeout_ms = 20000u;

    cfg->crc32 = eeprom_cfg_crc32(cfg);
}

uint8_t EEPROM_Storage_Load(SystemConfig_t *cfg)
{
    uint32_t magic;
    uint16_t version;
    uint8_t unit;

    if (!s_ready || (cfg == NULL)) {
        return 0u;
    }

    EEPROM_TRY_OK(EEPROM_ReadValue(&s_eeprom, EEPROM_ADDR_CFG_MAGIC, magic));
    EEPROM_TRY_OK(EEPROM_ReadValue(&s_eeprom, EEPROM_ADDR_CFG_VERSION, version));

    if ((magic != EEPROM_STORAGE_MAGIC_VALUE) || (version != EEPROM_STORAGE_LAYOUT_VERSION)) {
        return 0u;
    }

    cfg->magic = magic;
    cfg->layout_version = version;

    EEPROM_TRY_OK(EEPROM_ReadValue(&s_eeprom, EEPROM_ADDR_CFG_CRC32, cfg->crc32));

    EEPROM_TRY_OK(EEPROM_ReadValue(&s_eeprom, EEPROM_ADDR_PID_KP, cfg->pid.kp));
    EEPROM_TRY_OK(EEPROM_ReadValue(&s_eeprom, EEPROM_ADDR_PID_KI, cfg->pid.ki));
    EEPROM_TRY_OK(EEPROM_ReadValue(&s_eeprom, EEPROM_ADDR_PID_KD, cfg->pid.kd));
    EEPROM_TRY_OK(EEPROM_ReadValue(&s_eeprom, EEPROM_ADDR_PID_KFF, cfg->pid.ff));
    EEPROM_TRY_OK(EEPROM_ReadValue(&s_eeprom, EEPROM_ADDR_PID_OUT_MIN, cfg->pid.out_min));
    EEPROM_TRY_OK(EEPROM_ReadValue(&s_eeprom, EEPROM_ADDR_PID_OUT_MAX, cfg->pid.out_max));
    EEPROM_TRY_OK(EEPROM_ReadValue(&s_eeprom, EEPROM_ADDR_PID_I_MIN, cfg->pid.i_min));
    EEPROM_TRY_OK(EEPROM_ReadValue(&s_eeprom, EEPROM_ADDR_PID_I_MAX, cfg->pid.i_max));
    EEPROM_TRY_OK(EEPROM_ReadValue(&s_eeprom, EEPROM_ADDR_PID_TS_MS, cfg->pid.sample_time_ms));

    EEPROM_TRY_OK(EEPROM_ReadValue(&s_eeprom, EEPROM_ADDR_SENSOR_OFFSET_KPA, cfg->sensor_cal.offset_kpa));
    EEPROM_TRY_OK(EEPROM_ReadValue(&s_eeprom, EEPROM_ADDR_SENSOR_SCALE, cfg->sensor_cal.scale));

    EEPROM_TRY_OK(EEPROM_ReadValue(&s_eeprom, EEPROM_ADDR_PRESSURE_UNIT, unit));
    if (unit >= (uint8_t)SYS_PRESSURE_UNIT_COUNT) {
        unit = (uint8_t)SYS_PRESSURE_UNIT_MMHG;
    }
    cfg->unit = (PressureUnit_t)unit;

    EEPROM_TRY_OK(EEPROM_ReadValue(&s_eeprom, EEPROM_ADDR_MAX_SETPOINT_MMHG, cfg->max_setpoint_mmhg));
    EEPROM_TRY_OK(EEPROM_ReadValue(&s_eeprom, EEPROM_ADDR_CURRENT_SETPOINT_MMHG, cfg->current_setpoint_mmhg));
    EEPROM_TRY_OK(EEPROM_ReadValue(&s_eeprom, EEPROM_ADDR_STABLE_BAND_MMHG, cfg->stabilization.band_mmhg));
    EEPROM_TRY_OK(EEPROM_ReadValue(&s_eeprom, EEPROM_ADDR_STABLE_TIME_MS, cfg->stabilization.time_ms));

    if (cfg->current_setpoint_mmhg < 0.0f) {
        cfg->current_setpoint_mmhg = 0.0f;
    }
    if (cfg->current_setpoint_mmhg > cfg->max_setpoint_mmhg) {
        cfg->current_setpoint_mmhg = cfg->max_setpoint_mmhg;
    }

    EEPROM_TRY_OK(EEPROM_ReadValue(&s_eeprom, EEPROM_ADDR_LEAK_TARGET_MMHG, cfg->leak_test.target_mmhg));
    EEPROM_TRY_OK(EEPROM_ReadValue(&s_eeprom, EEPROM_ADDR_LEAK_HOLD_TIME_MS, cfg->leak_test.hold_time_ms));
    EEPROM_TRY_OK(EEPROM_ReadValue(&s_eeprom, EEPROM_ADDR_LEAK_MAX_DROP_MMHG, cfg->leak_test.max_drop_mmhg));
    EEPROM_TRY_OK(EEPROM_ReadValue(&s_eeprom, EEPROM_ADDR_LEAK_REACH_TIMEOUT_MS, cfg->leak_test.reach_timeout_ms));

    if (cfg->crc32 != eeprom_cfg_crc32(cfg)) {
        return 0u;
    }

    return 1u;
}

uint8_t EEPROM_Storage_Save(const SystemConfig_t *cfg)
{
    SystemConfig_t cfg_copy;
    uint8_t unit;

    if (!s_ready || (cfg == NULL)) {
        return 0u;
    }

    memcpy(&cfg_copy, cfg, sizeof(cfg_copy));
    cfg_copy.magic = EEPROM_STORAGE_MAGIC_VALUE;
    cfg_copy.layout_version = EEPROM_STORAGE_LAYOUT_VERSION;
    cfg_copy.crc32 = eeprom_cfg_crc32(&cfg_copy);

    unit = (uint8_t)cfg_copy.unit;

    EEPROM_TRY_OK(EEPROM_WriteValue(&s_eeprom, EEPROM_ADDR_CFG_MAGIC, cfg_copy.magic));
    EEPROM_TRY_OK(EEPROM_WriteValue(&s_eeprom, EEPROM_ADDR_CFG_VERSION, cfg_copy.layout_version));
    EEPROM_TRY_OK(EEPROM_WriteValue(&s_eeprom, EEPROM_ADDR_CFG_CRC32, cfg_copy.crc32));

    EEPROM_TRY_OK(EEPROM_WriteValue(&s_eeprom, EEPROM_ADDR_PID_KP, cfg_copy.pid.kp));
    EEPROM_TRY_OK(EEPROM_WriteValue(&s_eeprom, EEPROM_ADDR_PID_KI, cfg_copy.pid.ki));
    EEPROM_TRY_OK(EEPROM_WriteValue(&s_eeprom, EEPROM_ADDR_PID_KD, cfg_copy.pid.kd));
    EEPROM_TRY_OK(EEPROM_WriteValue(&s_eeprom, EEPROM_ADDR_PID_KFF, cfg_copy.pid.ff));
    EEPROM_TRY_OK(EEPROM_WriteValue(&s_eeprom, EEPROM_ADDR_PID_OUT_MIN, cfg_copy.pid.out_min));
    EEPROM_TRY_OK(EEPROM_WriteValue(&s_eeprom, EEPROM_ADDR_PID_OUT_MAX, cfg_copy.pid.out_max));
    EEPROM_TRY_OK(EEPROM_WriteValue(&s_eeprom, EEPROM_ADDR_PID_I_MIN, cfg_copy.pid.i_min));
    EEPROM_TRY_OK(EEPROM_WriteValue(&s_eeprom, EEPROM_ADDR_PID_I_MAX, cfg_copy.pid.i_max));
    EEPROM_TRY_OK(EEPROM_WriteValue(&s_eeprom, EEPROM_ADDR_PID_TS_MS, cfg_copy.pid.sample_time_ms));

    EEPROM_TRY_OK(EEPROM_WriteValue(&s_eeprom, EEPROM_ADDR_SENSOR_OFFSET_KPA, cfg_copy.sensor_cal.offset_kpa));
    EEPROM_TRY_OK(EEPROM_WriteValue(&s_eeprom, EEPROM_ADDR_SENSOR_SCALE, cfg_copy.sensor_cal.scale));
    EEPROM_TRY_OK(EEPROM_WriteValue(&s_eeprom, EEPROM_ADDR_PRESSURE_UNIT, unit));

    EEPROM_TRY_OK(EEPROM_WriteValue(&s_eeprom, EEPROM_ADDR_MAX_SETPOINT_MMHG, cfg_copy.max_setpoint_mmhg));
    EEPROM_TRY_OK(EEPROM_WriteValue(&s_eeprom, EEPROM_ADDR_CURRENT_SETPOINT_MMHG, cfg_copy.current_setpoint_mmhg));
    EEPROM_TRY_OK(EEPROM_WriteValue(&s_eeprom, EEPROM_ADDR_STABLE_BAND_MMHG, cfg_copy.stabilization.band_mmhg));
    EEPROM_TRY_OK(EEPROM_WriteValue(&s_eeprom, EEPROM_ADDR_STABLE_TIME_MS, cfg_copy.stabilization.time_ms));

    EEPROM_TRY_OK(EEPROM_WriteValue(&s_eeprom, EEPROM_ADDR_LEAK_TARGET_MMHG, cfg_copy.leak_test.target_mmhg));
    EEPROM_TRY_OK(EEPROM_WriteValue(&s_eeprom, EEPROM_ADDR_LEAK_HOLD_TIME_MS, cfg_copy.leak_test.hold_time_ms));
    EEPROM_TRY_OK(EEPROM_WriteValue(&s_eeprom, EEPROM_ADDR_LEAK_MAX_DROP_MMHG, cfg_copy.leak_test.max_drop_mmhg));
    EEPROM_TRY_OK(EEPROM_WriteValue(&s_eeprom, EEPROM_ADDR_LEAK_REACH_TIMEOUT_MS, cfg_copy.leak_test.reach_timeout_ms));

    return 1u;
}

uint8_t EEPROM_Storage_LoadDevKey(uint8_t key[32])
{
    uint32_t magic;
    uint16_t version;
    uint32_t crc;
    uint32_t calc_crc;

    memset(key, 0, 32u);

    if (!s_ready) {
        return 0u;
    }

    EEPROM_TRY_OK(EEPROM_ReadValue(&s_eeprom, EEPROM_ADDR_DEV_KEY_MAGIC, magic));
    EEPROM_TRY_OK(EEPROM_ReadValue(&s_eeprom, EEPROM_ADDR_DEV_KEY_VERSION, version));

    if ((magic != EEPROM_DEV_KEY_MAGIC_VALUE) || (version != EEPROM_DEV_KEY_LAYOUT_VERSION)) {
        return 0u; /* nunca provisionada - estado normal antes do bring-up de auth */
    }

    EEPROM_TRY_OK(EEPROM_Read(&s_eeprom, EEPROM_ADDR_DEV_KEY_BYTES, key, 32u));
    EEPROM_TRY_OK(EEPROM_ReadValue(&s_eeprom, EEPROM_ADDR_DEV_KEY_CRC32, crc));

    calc_crc = crc32_finish(crc32_update(crc32_seed(), key, 32u));
    if (crc != calc_crc) {
        memset(key, 0, 32u);
        return 0u;
    }

    return 1u;
}

uint8_t EEPROM_Storage_SaveDevKey(const uint8_t key[32])
{
    uint32_t crc;

    if (!s_ready) {
        return 0u;
    }

    crc = crc32_finish(crc32_update(crc32_seed(), key, 32u));

    EEPROM_TRY_OK(EEPROM_Write(&s_eeprom, EEPROM_ADDR_DEV_KEY_BYTES, key, 32u));
    EEPROM_TRY_OK(EEPROM_WriteValue(&s_eeprom, EEPROM_ADDR_DEV_KEY_CRC32, crc));
    {
        uint32_t magic = EEPROM_DEV_KEY_MAGIC_VALUE;
        uint16_t version = EEPROM_DEV_KEY_LAYOUT_VERSION;
        EEPROM_TRY_OK(EEPROM_WriteValue(&s_eeprom, EEPROM_ADDR_DEV_KEY_MAGIC, magic));
        EEPROM_TRY_OK(EEPROM_WriteValue(&s_eeprom, EEPROM_ADDR_DEV_KEY_VERSION, version));
    }

    return 1u;
}

/* ---- Fase 7.6: tabela de parametros, copias A/B -------------------------- */

static uint8_t  s_params_buf[EEPROM_PARAMS_SLOT_SIZE];
static uint32_t s_params_seq;     /* seq da copia mais nova valida */
static uint8_t  s_params_newest;  /* 0 = A, 1 = B, 0xFF = nenhuma */

static uint16_t params_slot_addr(uint8_t slot)
{
    return (slot == 0u) ? (uint16_t)EEPROM_ADDR_PARAMS_A : (uint16_t)EEPROM_ADDR_PARAMS_B;
}

/* Le a copia `slot` em s_params_buf; 1 se valida (seq em *seq). */
static uint8_t params_read_slot(uint8_t slot, uint32_t *seq)
{
    if (EEPROM_Read(&s_eeprom, params_slot_addr(slot), s_params_buf,
                    (uint16_t)EEPROM_PARAMS_SLOT_SIZE) != EEPROM_OK) {
        return 0u;
    }
    return Params_ValidateBlob(s_params_buf, sizeof(s_params_buf), seq);
}

uint16_t EEPROM_Storage_LoadParams(void)
{
    uint32_t seq_a = 0u;
    uint32_t seq_b = 0u;
    uint8_t ok_a;
    uint8_t ok_b;
    uint8_t pick;

    s_params_newest = 0xFFu;
    s_params_seq = 0u;
    if (s_ready == 0u) {
        return 0u;
    }
    ok_a = params_read_slot(0u, &seq_a);
    ok_b = params_read_slot(1u, &seq_b);
    if ((ok_a == 0u) && (ok_b == 0u)) {
        return 0u;
    }
    /* Mais nova valida. Comparacao com diferenca com sinal: continua certa
     * se o contador de 32 bits um dia der a volta. */
    if ((ok_a != 0u) && ((ok_b == 0u) || ((int32_t)(seq_a - seq_b) > 0))) {
        pick = 0u;
    } else {
        pick = 1u;
    }
    if (pick == 1u) {
        /* s_params_buf ficou com a ultima lida (B) - ja' e' a escolhida */
        s_params_seq = seq_b;
    } else {
        (void)params_read_slot(0u, &seq_a);
        s_params_seq = seq_a;
    }
    s_params_newest = pick;
    return Params_ApplyBlob(s_params_buf, sizeof(s_params_buf));
}

uint8_t EEPROM_Storage_SaveParams(uint32_t *out_seq)
{
    uint8_t slot;
    uint32_t seq = s_params_seq + 1u;
    uint32_t check_seq = 0u;
    size_t len;

    if (s_ready == 0u) {
        return 0u;
    }
    slot = (s_params_newest == 0u) ? 1u : 0u; /* a outra; sem nenhuma, comeca na A */
    len = Params_Serialize(s_params_buf, sizeof(s_params_buf), seq);
    if (len == 0u) {
        return 0u;
    }
    EEPROM_TRY_OK(EEPROM_Write(&s_eeprom, params_slot_addr(slot), s_params_buf, (uint16_t)len));

    /* Confere lendo de volta (EEPROM com defeito/escrita incompleta). */
    if ((params_read_slot(slot, &check_seq) == 0u) || (check_seq != seq)) {
        return 0u;
    }
    s_params_seq = seq;
    s_params_newest = slot;
    Params_MarkSaved();
    if (out_seq != NULL) {
        *out_seq = seq;
    }
    return 1u;
}

/* ---- Fase 7.8: registro de calibracao, copias A/B ------------------------ */

static uint8_t  s_cal_buf[EEPROM_CAL_SLOT_SIZE];
static uint32_t s_cal_seq;
static uint8_t  s_cal_newest = 0xFFu; /* 0 = A, 1 = B, 0xFF = nenhuma */

static uint16_t cal_slot_addr(uint8_t slot)
{
    return (slot == 0u) ? (uint16_t)EEPROM_ADDR_CAL_A : (uint16_t)EEPROM_ADDR_CAL_B;
}

static uint8_t cal_read_slot(uint8_t slot, Cal_Record_t *rec, uint32_t *seq)
{
    if (EEPROM_Read(&s_eeprom, cal_slot_addr(slot), s_cal_buf, (uint16_t)CAL_RECORD_BLOB_LEN) != EEPROM_OK) {
        return 0u;
    }
    return Cal_RecordParse(s_cal_buf, CAL_RECORD_BLOB_LEN, rec, seq);
}

uint8_t EEPROM_Storage_LoadCal(Cal_Record_t *out)
{
    Cal_Record_t a;
    Cal_Record_t b;
    uint32_t seq_a = 0u;
    uint32_t seq_b = 0u;
    uint8_t ok_a;
    uint8_t ok_b;

    Cal_RecordFactory(out);
    s_cal_newest = 0xFFu;
    s_cal_seq = 0u;
    if (s_ready == 0u) {
        return 0u;
    }
    ok_a = cal_read_slot(0u, &a, &seq_a);
    ok_b = cal_read_slot(1u, &b, &seq_b);
    if ((ok_a != 0u) && ((ok_b == 0u) || ((int32_t)(seq_a - seq_b) > 0))) {
        *out = a;
        s_cal_seq = seq_a;
        s_cal_newest = 0u;
        return 1u;
    }
    if (ok_b != 0u) {
        *out = b;
        s_cal_seq = seq_b;
        s_cal_newest = 1u;
        return 1u;
    }
    return 0u;
}

uint8_t EEPROM_Storage_SaveCal(const Cal_Record_t *rec)
{
    Cal_Record_t check;
    uint32_t seq = s_cal_seq + 1u;
    uint32_t check_seq = 0u;
    uint8_t slot;

    if ((s_ready == 0u) || (rec == NULL)) {
        return 0u;
    }
    slot = (s_cal_newest == 0u) ? 1u : 0u;
    if (Cal_RecordSerialize(rec, seq, s_cal_buf, sizeof(s_cal_buf)) == 0u) {
        return 0u;
    }
    EEPROM_TRY_OK(EEPROM_Write(&s_eeprom, cal_slot_addr(slot), s_cal_buf, (uint16_t)CAL_RECORD_BLOB_LEN));
    if ((cal_read_slot(slot, &check, &check_seq) == 0u) || (check_seq != seq)) {
        return 0u;
    }
    s_cal_seq = seq;
    s_cal_newest = slot;
    return 1u;
}

/* ---- 2026-12: sessao da IHM, copias A/B --------------------------------- */

static uint8_t  s_sess_buf[EEPROM_SESSION_RECORD_LEN];
static uint32_t s_sess_seq;
static uint8_t  s_sess_newest = 0xFFu;

static uint32_t sess_get_u32(const uint8_t *p)
{
    return (uint32_t)p[0] | ((uint32_t)p[1] << 8) | ((uint32_t)p[2] << 16) | ((uint32_t)p[3] << 24);
}

static void sess_put_u32(uint8_t *p, uint32_t v)
{
    p[0] = (uint8_t)v;
    p[1] = (uint8_t)(v >> 8);
    p[2] = (uint8_t)(v >> 16);
    p[3] = (uint8_t)(v >> 24);
}

static uint16_t sess_slot_addr(uint8_t slot)
{
    return (slot == 0u) ? EEPROM_ADDR_SESSION_A : EEPROM_ADDR_SESSION_B;
}

/* Layout: magic u32, seq u32, operador u16, paciente u16, medida u8, 3 B zero, CRC32 dos 16 primeiros. */
static uint8_t sess_read_slot(uint8_t slot, uint32_t *seq, uint16_t *op, uint16_t *part, uint8_t *measure)
{
    uint8_t *b = s_sess_buf;

    if (EEPROM_Read(&s_eeprom, sess_slot_addr(slot), b, EEPROM_SESSION_RECORD_LEN) != EEPROM_OK) {
        return 0u;
    }
    if ((sess_get_u32(&b[0]) != EEPROM_SESSION_MAGIC_VALUE) ||
        (sess_get_u32(&b[16]) != crc32_finish(crc32_update(crc32_seed(), b, 16u)))) {
        return 0u;
    }
    *seq = sess_get_u32(&b[4]);
    *op = (uint16_t)((uint16_t)b[8] | ((uint16_t)b[9] << 8));
    *part = (uint16_t)((uint16_t)b[10] | ((uint16_t)b[11] << 8));
    *measure = b[12];
    return 1u;
}

uint8_t EEPROM_Storage_LoadSession(uint16_t *operator_id, uint16_t *participant_id, uint8_t *measure)
{
    uint32_t seq[2] = { 0u, 0u };
    uint16_t op[2] = { 0u, 0u };
    uint16_t part[2] = { 0u, 0u };
    uint8_t meas[2] = { 0u, 0u };
    uint8_t ok[2];
    uint8_t pick;

    s_sess_newest = 0xFFu;
    s_sess_seq = 0u;
    if ((s_ready == 0u) || (operator_id == NULL) || (participant_id == NULL) || (measure == NULL)) {
        return 0u;
    }
    ok[0] = sess_read_slot(0u, &seq[0], &op[0], &part[0], &meas[0]);
    ok[1] = sess_read_slot(1u, &seq[1], &op[1], &part[1], &meas[1]);
    if ((ok[0] == 0u) && (ok[1] == 0u)) {
        return 0u;
    }
    pick = (uint8_t)(((ok[0] != 0u) && ((ok[1] == 0u) || ((int32_t)(seq[0] - seq[1]) > 0))) ? 0u : 1u);
    s_sess_newest = pick;
    s_sess_seq = seq[pick];
    *operator_id = op[pick];
    *participant_id = part[pick];
    *measure = meas[pick];
    return 1u;
}

uint8_t EEPROM_Storage_SaveSession(uint16_t operator_id, uint16_t participant_id, uint8_t measure)
{
    uint32_t seq = s_sess_seq + 1u;
    uint32_t check_seq = 0u;
    uint16_t check_op = 0u;
    uint16_t check_part = 0u;
    uint8_t check_meas = 0u;
    uint8_t slot;
    uint8_t *b = s_sess_buf;

    if (s_ready == 0u) {
        return 0u;
    }
    slot = (s_sess_newest == 0u) ? 1u : 0u;
    memset(b, 0, sizeof(s_sess_buf));
    sess_put_u32(&b[0], EEPROM_SESSION_MAGIC_VALUE);
    sess_put_u32(&b[4], seq);
    b[8] = (uint8_t)operator_id;
    b[9] = (uint8_t)(operator_id >> 8);
    b[10] = (uint8_t)participant_id;
    b[11] = (uint8_t)(participant_id >> 8);
    b[12] = measure;
    sess_put_u32(&b[16], crc32_finish(crc32_update(crc32_seed(), b, 16u)));
    EEPROM_TRY_OK(EEPROM_Write(&s_eeprom, sess_slot_addr(slot), b, EEPROM_SESSION_RECORD_LEN));
    if ((sess_read_slot(slot, &check_seq, &check_op, &check_part, &check_meas) == 0u) || (check_seq != seq)) {
        return 0u;
    }
    s_sess_seq = seq;
    s_sess_newest = slot;
    return 1u;
}

/* ---- 2026-12: modelo do sensor ------------------------------------------ */

uint8_t EEPROM_Storage_LoadSensorModel(uint32_t *model)
{
    uint8_t b[EEPROM_SENSOR_RECORD_LEN];

    if ((s_ready == 0u) || (model == NULL)) {
        return 0u;
    }
    EEPROM_TRY_OK(EEPROM_Read(&s_eeprom, EEPROM_ADDR_SENSOR_MODEL, b, EEPROM_SENSOR_RECORD_LEN));
    if ((sess_get_u32(&b[0]) != EEPROM_SENSOR_MAGIC_VALUE) ||
        (sess_get_u32(&b[8]) != crc32_finish(crc32_update(crc32_seed(), b, 8u)))) {
        return 0u;
    }
    *model = sess_get_u32(&b[4]);
    return 1u;
}

uint8_t EEPROM_Storage_SaveSensorModel(uint32_t model)
{
    uint8_t b[EEPROM_SENSOR_RECORD_LEN];
    uint32_t check = 0u;

    if (s_ready == 0u) {
        return 0u;
    }
    sess_put_u32(&b[0], EEPROM_SENSOR_MAGIC_VALUE);
    sess_put_u32(&b[4], model);
    sess_put_u32(&b[8], crc32_finish(crc32_update(crc32_seed(), b, 8u)));
    EEPROM_TRY_OK(EEPROM_Write(&s_eeprom, EEPROM_ADDR_SENSOR_MODEL, b, EEPROM_SENSOR_RECORD_LEN));
    return ((EEPROM_Storage_LoadSensorModel(&check) != 0u) && (check == model)) ? 1u : 0u;
}
