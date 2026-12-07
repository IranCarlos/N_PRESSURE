/*
 * Name: Iran Sousa
 * Company: Dynaminds Electronics
 * Contact: dynamindelectronics@gmail.com
 * Created: 2026-07-24
 * Modified: 2026-08-03
 */

#ifndef EEPROM_STORAGE_H
#define EEPROM_STORAGE_H

#include <stdint.h>
#include "system_types.h"

#ifdef __cplusplus
extern "C" {
#endif

/**
 * @file eeprom_storage.h
 * @brief Persistent storage address map.
 *
 * This file defines a maintenance-friendly EEPROM address map using one
 * #define per variable. Addresses are intentionally spaced to allow future
 * expansion without forcing remaps of existing fields.
 *
 * Os tipos de dominio persistidos aqui (SystemConfig_t etc.) vivem em
 * system_types.h — este modulo so' define ONDE cada campo fica gravado.
 */

/** @brief Validation constant for stored configuration block. */
#define EEPROM_STORAGE_MAGIC_VALUE                 (0xA5A55A5AU)

/** @brief Current EEPROM layout version. Increment on incompatible changes.
 *
 * 0x0002 -> 0x0003 (2026-10): out_max default corrigido (1000.0f -> 40.0f,
 * ver EEPROM_Storage_LoadDefaults() em eeprom_storage_io.c) — nao e'
 * mudanca de layout de bytes, mas precisa forcar o reload dos defaults em
 * qualquer EEPROM que ja' tenha o valor antigo gravado (inclusive a de
 * bancada usada nesta sessao); bump de versao e' o mecanismo que ja'
 * existe pra isso (EEPROM_Storage_Load() recusa blob de versao diferente
 * e quem chama cai pros defaults). */
#define EEPROM_STORAGE_LAYOUT_VERSION              (0x0003U)

/* ========================================================================== */
/* EEPROM map (bytes) - metadata                                               */
/* ========================================================================== */

/** @brief uint32_t: configuration magic value. */
#define EEPROM_ADDR_CFG_MAGIC                      (0x0000U)

/** @brief uint16_t: configuration layout version. */
#define EEPROM_ADDR_CFG_VERSION                    (0x0010U)

/** @brief uint32_t: CRC32 of configuration payload (implementation-defined). */
#define EEPROM_ADDR_CFG_CRC32                      (0x0020U)

/* ========================================================================== */
/* EEPROM map (bytes) - PID + feedforward                                      */
/* ========================================================================== */

/** @brief float: proportional gain. */
#define EEPROM_ADDR_PID_KP                         (0x0100U)

/** @brief float: integral gain. */
#define EEPROM_ADDR_PID_KI                         (0x0110U)

/** @brief float: derivative gain. */
#define EEPROM_ADDR_PID_KD                         (0x0120U)

/** @brief float: feedforward gain (pressure-to-command). */
#define EEPROM_ADDR_PID_KFF                        (0x0130U)

/** @brief float: control output minimum limit (DAC units or normalized). */
#define EEPROM_ADDR_PID_OUT_MIN                    (0x0140U)

/** @brief float: control output maximum limit (DAC units or normalized). */
#define EEPROM_ADDR_PID_OUT_MAX                    (0x0150U)

/** @brief float: integral term minimum clamp. */
#define EEPROM_ADDR_PID_I_MIN                      (0x0160U)

/** @brief float: integral term maximum clamp. */
#define EEPROM_ADDR_PID_I_MAX                      (0x0170U)

/** @brief uint16_t: control period in milliseconds. */
#define EEPROM_ADDR_PID_TS_MS                      (0x0180U)

/* ========================================================================== */
/* EEPROM map (bytes) - sensor + unit                                          */
/* ========================================================================== */

/** @brief float: pressure sensor offset in kPa. */
#define EEPROM_ADDR_SENSOR_OFFSET_KPA              (0x0200U)

/** @brief float: pressure sensor gain/scale correction. */
#define EEPROM_ADDR_SENSOR_SCALE                   (0x0210U)

/** @brief uint8_t: selected pressure unit (see PressureUnit_t). */
#define EEPROM_ADDR_PRESSURE_UNIT                  (0x0220U)

/* ========================================================================== */
/* EEPROM map (bytes) - behavior and safety limits                             */
/* ========================================================================== */

/** @brief float: user setpoint upper limit in mmHg (hard cap per sensor:
 *  PRESSURE_SETPOINT_LIMIT_MMHG in pressure_sensor_model.h, max 300 mmHg). */
#define EEPROM_ADDR_MAX_SETPOINT_MMHG              (0x0300U)

/** @brief float: stabilization band around setpoint in mmHg. */
#define EEPROM_ADDR_STABLE_BAND_MMHG               (0x0310U)

/** @brief uint32_t: time required inside band to declare stabilized. */
#define EEPROM_ADDR_STABLE_TIME_MS                 (0x0320U)

/** @brief float: current user-selected setpoint in mmHg. */
#define EEPROM_ADDR_CURRENT_SETPOINT_MMHG          (0x0330U)

/* ========================================================================== */
/* EEPROM map (bytes) - leak test                                              */
/* ========================================================================== */

/** @brief float: leak-test target pressure in mmHg. */
#define EEPROM_ADDR_LEAK_TARGET_MMHG               (0x0400U)

/** @brief uint32_t: leak-test hold duration in milliseconds. */
#define EEPROM_ADDR_LEAK_HOLD_TIME_MS              (0x0410U)

/** @brief float: max allowed pressure drop during leak test (mmHg). */
#define EEPROM_ADDR_LEAK_MAX_DROP_MMHG             (0x0420U)

/** @brief uint32_t: timeout to reach leak-test target pressure (ms). */
#define EEPROM_ADDR_LEAK_REACH_TIMEOUT_MS          (0x0430U)

/* ========================================================================== */
/* EEPROM map (bytes) - chave DEV do protocolo USB (Fase 7.2)                  */
/* ========================================================================== */
/* Regiao PROPOSITALMENTE separada do magic/versao de SystemConfig_t acima -
 * a chave de autenticacao DEV nao pode ser perdida so' porque o layout de
 * CONFIGURACAO mudou de versao (EEPROM_STORAGE_LAYOUT_VERSION bump). Ver
 * Core/Services/UsbProto/Inc/usb_proto_auth.h e eeprom_storage_io.c
 * (EEPROM_Storage_LoadDevKey/SaveDevKey). */

/** @brief uint32_t: magic desta regiao (independente de EEPROM_STORAGE_MAGIC_VALUE). */
#define EEPROM_ADDR_DEV_KEY_MAGIC                  (0x0500U)

/** @brief uint16_t: versao do layout desta regiao. */
#define EEPROM_ADDR_DEV_KEY_VERSION                (0x0510U)

/** @brief uint8_t[32]: chave DEV (HMAC-SHA256), nunca comitada - ver
 *  tools/gen_dev_key.py e Core/Services/UsbProto/Inc/dev_key_secret.h.example. */
#define EEPROM_ADDR_DEV_KEY_BYTES                  (0x0520U)

/** @brief uint32_t: CRC32 dos 32 bytes da chave. */
#define EEPROM_ADDR_DEV_KEY_CRC32                  (0x0540U)

#define EEPROM_DEV_KEY_MAGIC_VALUE                 (0x4B455944U) /* "DYEK" lido como LE */
#define EEPROM_DEV_KEY_LAYOUT_VERSION               (0x0001U)

/* ---- Fase 7.6: tabela de parametros de controle (Core/Services/Params) ----
 * Duas copias (A/B) do bloco serializado por Params_Serialize() (magic,
 * versao, seq, pares id/valor, CRC32). Gravar sempre na copia que NAO tem
 * o seq mais novo: um corte de energia no meio da escrita estraga so' a
 * copia sendo escrita, a outra continua valida. Na carga vale a copia
 * valida de maior seq. 512 B cada (bloco atual ~300 B; cabe 64 pares). */
#define EEPROM_ADDR_PARAMS_A                       (0x0600U)
#define EEPROM_ADDR_PARAMS_B                       (0x0800U)
#define EEPROM_PARAMS_SLOT_SIZE                    (0x0200U)

/* ---- Fase 7.8: calibracao do sensor (Core/Services/Calibration) ----------
 * Mesmo esquema A/B dos parametros, registro de 40 B (Cal_RecordSerialize),
 * uma pagina de 64 B por copia (gravacao numa escrita so'). Autoridade da
 * calibracao a partir da Fase 7.8 - o campo sensor_cal do bloco legado de
 * SystemConfig_t deixou de ser lido no bring-up. */
#define EEPROM_ADDR_CAL_A                          (0x0A00U)
#define EEPROM_ADDR_CAL_B                          (0x0A40U)
#define EEPROM_CAL_SLOT_SIZE                       (0x0040U)

/* ---- 2026-12: ultimo operador/paciente/medida da IHM ----------------------
 * Mesmo esquema A/B, registro de 20 B (magic, seq, operador, paciente,
 * medida, CRC32), uma pagina por copia. Perder as duas so' volta a 0. */
#define EEPROM_ADDR_SESSION_A                      (0x0A80U)
#define EEPROM_ADDR_SESSION_B                      (0x0AC0U)
#define EEPROM_SESSION_MAGIC_VALUE                 (0x53455353U) /* "SESS" */
#define EEPROM_SESSION_RECORD_LEN                  (20U)

/* ---- 2026-12: modelo do sensor com que a calibracao/limites foram feitos --
 * magic u32, modelo u32 (PRESSURE_SENSOR_*), CRC32 dos 8 primeiros. */
#define EEPROM_ADDR_SENSOR_MODEL                   (0x0B00U)
#define EEPROM_SENSOR_MAGIC_VALUE                  (0x524E5353U) /* "SSNR" */
#define EEPROM_SENSOR_RECORD_LEN                   (12U)

#ifdef __cplusplus
}
#endif

#endif /* EEPROM_STORAGE_H */
