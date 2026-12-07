/*
 * Name: Iran Sousa
 * Company: Dynaminds Electronics
 * Contact: dynamindelectronics@gmail.com
 * Created: 2026-12-06
 *
 * Troca do sensor de pressao (MPXV7025DP <-> MPXV5100GP). O firmware e'
 * compilado para um sensor (pressure_sensor_model.h); a EEPROM guarda com
 * qual sensor a calibracao e os limites foram feitos. Se o boot encontra um
 * modelo diferente, a calibracao volta a' de fabrica e os limites que
 * dependem do sensor voltam ao padrao do sensor novo, e o log de auditoria
 * registra a troca.
 */
#ifndef SENSOR_CHANGE_H
#define SENSOR_CHANGE_H

#include <stdint.h>
#include "calibration.h"

#ifdef __cplusplus
extern "C" {
#endif

/* Chamar no boot depois de EEPROM_Storage_LoadParams()/LoadCal() e antes de
 * CalManager_Init(). `cal` e' o registro carregado; volta de fabrica se o
 * sensor mudou. `had_saved` = algo veio da EEPROM (parametros ou calibracao):
 * sem registro do modelo, isso so' pode ter sido feito com o MPXV7025DP, o
 * unico sensor antes de 2026-12. Devolve 1 se houve troca. */
uint8_t SensorChange_Check(Cal_Record_t *cal, uint8_t had_saved);

/* Com o RTOS e o cartao rodando: grava a troca no log de auditoria (uma vez). */
void SensorChange_PollLog(void);

#ifdef __cplusplus
}
#endif

#endif /* SENSOR_CHANGE_H */
