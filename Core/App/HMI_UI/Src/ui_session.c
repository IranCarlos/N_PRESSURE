/*
 * Name: Iran Sousa
 * Company: Dynaminds Electronics
 * Contact: dynamindelectronics@gmail.com
 * Created: 2026-10-12
 * Modified: 2026-12-06
 */

#include "ui_session.h"
#include "ui_backend.h"

#define UI_PARTICIPANT_MAX (999u)

static UiSession_t s_session;
static uint16_t s_saved_operator;
static uint16_t s_saved_participant;
static uint8_t s_saved_measure;

/* Grava so' quando muda: cada gravacao e' uma pagina da EEPROM. */
static void persist(void)
{
    if ((s_session.operator_id != s_saved_operator) || (s_session.participant_id != s_saved_participant) ||
        (s_session.measure != s_saved_measure)) {
        s_saved_operator = s_session.operator_id;
        s_saved_participant = s_session.participant_id;
        s_saved_measure = s_session.measure;
        UiBackend_SaveSession(s_session.operator_id, s_session.participant_id, s_session.measure);
    }
}

void UiSession_Init(void)
{
    s_session.operator_id = 0u;
    s_session.participant_id = 0u;
    s_session.cycle_number = 0u;
    s_session.measure = 1u;
    s_session.done_participant = 0u;
    s_session.redo_available = 0u;
    s_session.buzzer_enabled = 1u;
    s_session.click_enabled = 1u;
    s_saved_operator = 0u;
    s_saved_participant = 0u;
    s_saved_measure = 1u;
    UiBackend_SetClickSound(true);
}

void UiSession_Restore(void)
{
    uint16_t op = 0u;
    uint16_t part = 0u;
    uint8_t measure = 1u;

    if (!UiBackend_LoadSession(&op, &part, &measure)) {
        return;
    }
    if ((measure < 1u) || (measure > UI_SERIES_LENGTH)) {
        measure = 1u;
    }
    s_session.operator_id = op;
    s_session.participant_id = (part > UI_PARTICIPANT_MAX) ? (uint16_t)UI_PARTICIPANT_MAX : part;
    s_session.measure = measure;
    s_session.redo_available = 0u;
    s_saved_operator = s_session.operator_id;
    s_saved_participant = s_session.participant_id;
    s_saved_measure = s_session.measure;
}

UiSession_t * UiSession_Get(void)
{
    return &s_session;
}

void UiSession_SetOperator(uint16_t operator_id)
{
    s_session.operator_id = operator_id;
    persist();
}

void UiSession_SetParticipant(uint16_t participant_id)
{
    if (participant_id != s_session.participant_id) {
        s_session.measure = 1u;
    }
    s_session.participant_id = participant_id;
    s_session.redo_available = 0u;
    persist();
}

UiSeriesStep_t UiSession_SeriesOnResult(bool counted)
{
    if (!counted) {
        return UI_SERIES_REPEAT;
    }
    if (s_session.measure >= UI_SERIES_LENGTH) {
        s_session.done_participant = s_session.participant_id;
        s_session.redo_available = 1u;
        if (s_session.participant_id < UI_PARTICIPANT_MAX) {
            s_session.participant_id++;
        }
        s_session.measure = 1u;
        persist();
        return UI_SERIES_COMPLETE;
    }
    s_session.measure++;
    persist();
    return UI_SERIES_NEXT;
}

void UiSession_SeriesRestart(void)
{
    s_session.measure = 1u;
    persist();
}

void UiSession_RedoPrevious(void)
{
    if (s_session.redo_available != 0u) {
        s_session.participant_id = s_session.done_participant;
        s_session.redo_available = 0u;
    }
    UiSession_SeriesRestart();
}

void UiSession_SetClickEnabled(uint8_t enabled)
{
    s_session.click_enabled = (enabled != 0u) ? 1u : 0u;
    UiBackend_SetClickSound(enabled != 0u);
}

void UiSession_SetBuzzerEnabled(uint8_t enabled)
{
    s_session.buzzer_enabled = (enabled != 0u) ? 1u : 0u;
}

void UiSession_NextCycle(void)
{
    s_session.cycle_number++;
    s_session.redo_available = 0u; /* comecou o proximo: "refazer" deixa de valer */
}

void UiSession_Beep(uint16_t freq_hz, uint16_t duration_ms)
{
    if (s_session.buzzer_enabled != 0u) {
        UiBackend_BuzzerBeep(freq_hz, duration_ms);
    }
}
