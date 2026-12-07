/* Serie de 3 medidas por paciente (ui_session). */
#include "ui_session.h"
#include "ui_backend.h"
#include <stdio.h>

static int s_fail;
static int s_beeps;
static int s_click;
#define CHECK(c) do { if (!(c)) { printf("FALHA %s:%d: %s\n", __FILE__, __LINE__, #c); s_fail++; } } while (0)

void UiBackend_BuzzerBeep(uint16_t freq_hz, uint16_t duration_ms)
{
    (void)freq_hz;
    (void)duration_ms;
    s_beeps++;
}

void UiBackend_SetClickSound(bool enabled)
{
    s_click = enabled ? 1 : 0;
}

/* EEPROM de mentira: so' o ultimo registro gravado. */
static int s_saves;
static bool s_stored;
static uint16_t s_st_op;
static uint16_t s_st_part;
static uint8_t s_st_meas;

bool UiBackend_LoadSession(uint16_t *operator_id, uint16_t *participant_id, uint8_t *measure)
{
    if (!s_stored) {
        return false;
    }
    *operator_id = s_st_op;
    *participant_id = s_st_part;
    *measure = s_st_meas;
    return true;
}

void UiBackend_SaveSession(uint16_t operator_id, uint16_t participant_id, uint8_t measure)
{
    s_saves++;
    s_stored = true;
    s_st_op = operator_id;
    s_st_part = participant_id;
    s_st_meas = measure;
}

static void test_three_counted_measures_complete(void)
{
    UiSession_t *s = UiSession_Get();

    UiSession_Init();
    UiSession_SetParticipant(5u);
    CHECK(s->measure == 1u);
    CHECK(UiSession_SeriesOnResult(true) == UI_SERIES_NEXT);
    CHECK(s->measure == 2u);
    CHECK(UiSession_SeriesOnResult(true) == UI_SERIES_NEXT);
    CHECK(s->measure == 3u);
    CHECK(UiSession_SeriesOnResult(true) == UI_SERIES_COMPLETE);
    /* segue sozinho ao proximo paciente */
    CHECK(s->participant_id == 6u);
    CHECK(s->measure == 1u);
    CHECK(s->done_participant == 5u);
}

static void test_redo_previous_returns_to_finished_patient(void)
{
    UiSession_t *s = UiSession_Get();

    UiSession_Init();
    UiSession_SetParticipant(9u);
    (void)UiSession_SeriesOnResult(true);
    (void)UiSession_SeriesOnResult(true);
    (void)UiSession_SeriesOnResult(true);
    CHECK(s->participant_id == 10u);
    UiSession_RedoPrevious();
    CHECK(s->participant_id == 9u);
    CHECK(s->measure == 1u);
    UiSession_RedoPrevious(); /* so' uma vez */
    CHECK(s->participant_id == 9u);
}

static void test_redo_not_available_after_next_cycle(void)
{
    UiSession_t *s = UiSession_Get();

    UiSession_Init();
    UiSession_SetParticipant(0u);
    (void)UiSession_SeriesOnResult(true);
    (void)UiSession_SeriesOnResult(true);
    (void)UiSession_SeriesOnResult(true);
    CHECK(s->participant_id == 1u);
    UiSession_NextCycle(); /* pedal: comecou o paciente 1 */
    UiSession_RedoPrevious();
    CHECK(s->participant_id == 1u);
}

static void test_session_survives_power_off(void)
{
    UiSession_t *s = UiSession_Get();
    int saves;

    s_stored = false;
    UiSession_Init();
    UiSession_Restore(); /* nada salvo: fica zerado */
    CHECK((s->operator_id == 0u) && (s->participant_id == 0u) && (s->measure == 1u));
    UiSession_SetOperator(3u);
    UiSession_SetParticipant(42u);
    (void)UiSession_SeriesOnResult(true);
    CHECK(s_stored && (s_st_op == 3u) && (s_st_part == 42u) && (s_st_meas == 2u));
    saves = s_saves;
    UiSession_SetParticipant(42u); /* sem mudanca: nao grava */
    UiSession_SetOperator(3u);
    CHECK(s_saves == saves);

    UiSession_Init(); /* "desliga e liga" */
    CHECK(s->participant_id == 0u);
    UiSession_Restore();
    CHECK((s->operator_id == 3u) && (s->participant_id == 42u) && (s->measure == 2u));
    CHECK(s_saves == saves); /* restaurar nao regrava */

    s_st_meas = 7u; /* medida fora da faixa no registro: recomeca a serie */
    UiSession_Init();
    UiSession_Restore();
    CHECK(s->measure == 1u);
}

static void test_aborted_repeats_same_measure(void)
{
    UiSession_t *s = UiSession_Get();

    UiSession_Init();
    CHECK(UiSession_SeriesOnResult(true) == UI_SERIES_NEXT);
    CHECK(UiSession_SeriesOnResult(false) == UI_SERIES_REPEAT);
    CHECK(s->measure == 2u);
}

static void test_redo_and_new_patient_restart(void)
{
    UiSession_t *s = UiSession_Get();

    UiSession_Init();
    UiSession_SetParticipant(5u);
    (void)UiSession_SeriesOnResult(true);
    UiSession_SetParticipant(5u); /* confirmar o mesmo paciente nao zera a serie */
    CHECK(s->measure == 2u);
    UiSession_SetParticipant(6u);
    CHECK(s->measure == 1u);
    (void)UiSession_SeriesOnResult(true);
    UiSession_SeriesRestart();
    CHECK(s->measure == 1u);
    CHECK(s->participant_id == 6u);
}


static void test_sound_switches_are_independent(void)
{
    UiSession_Init();
    s_beeps = 0;
    UiSession_SetClickEnabled(0u);
    CHECK(s_click == 0);
    UiSession_Beep(1000u, 10u);
    CHECK(s_beeps == 1); /* som do ensaio segue ligado */
    UiSession_SetClickEnabled(1u);
    UiSession_SetBuzzerEnabled(0u);
    CHECK(s_click == 1);
    UiSession_Beep(1000u, 10u);
    CHECK(s_beeps == 1);
}

int main(void)
{
    test_three_counted_measures_complete();
    test_aborted_repeats_same_measure();
    test_redo_and_new_patient_restart();
    test_redo_previous_returns_to_finished_patient();
    test_redo_not_available_after_next_cycle();
    test_session_survives_power_off();
    test_sound_switches_are_independent();
    printf(s_fail ? "ui_series: %d FALHA(S)\n" : "ui_series: OK\n", s_fail);
    return s_fail != 0;
}
