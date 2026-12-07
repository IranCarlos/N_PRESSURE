/*
 * Name: Iran Sousa
 * Company: Dynaminds Electronics
 * Contact: dynamindelectronics@gmail.com
 * Created: 2026-10-14
 *
 * Tabela de comando->handler do protocolo USB (Apêndice A do prompt do
 * projeto). Fase 7.1: CMD_HELLO e CMD_GET_STATUS. Fase 7.2: sessão
 * USER/DEV via CMD_AUTH_CHALLENGE/RESPONSE/LOGOUT (ver usb_proto_auth.h) e
 * checagem de papel por comando. Fase 7.3: SET_SETPOINT, SET_DATETIME,
 * START_TEST, ABORT_TEST e SET_OPERATOR (papel U,D - acesso livre),
 * executados por UsbProtoActions_t injetadas. Os demais códigos do
 * Apêndice A já ficam reservados como defines (comentados com a sub-fase
 * que vai implementá-los) pra não precisar renumerar nada depois.
 *
 * C puro, sem HAL: os dados de status vêm de fora via UsbProtoStatusSnapshot_t
 * e a sessão de autenticação via UsbProtoAuthSession_t (usb_proto_auth.h) -
 * quem chama (Core/Src/main.c, StartUsbProtoTask) é quem conhece
 * SystemRuntime_t/ControlLoop_Get*()/UID_BASE e preenche o ctx; este módulo
 * só serializa/despacha, igual ControlLoop_Init() injeta os pinos em vez de
 * incluir main.h.
 */
#ifndef USB_PROTO_DISPATCH_H
#define USB_PROTO_DISPATCH_H

#include <stddef.h>
#include <stdint.h>
#include "usb_proto_auth.h"
#include "usb_telemetry.h"

#ifdef __cplusplus
extern "C" {
#endif

/* Apêndice A: máscara de papel U=USER, D=DEV. Checada de verdade a partir
 * desta entrega (Fase 7.2) para os comandos que já existem - HELLO/
 * GET_STATUS continuam "U,D" (qualquer sessão), AUTH_CHALLENGE/RESPONSE só
 * em sessão USER, AUTH_LOGOUT só em sessão DEV (ver handlers em
 * usb_proto_dispatch.c). */
#define USB_PROTO_CMD_HELLO            (0x0001U) /* U,D - Fase 7.1 */
#define USB_PROTO_CMD_GET_STATUS       (0x0002U) /* U,D - Fase 7.1 */
#define USB_PROTO_CMD_SET_SETPOINT     (0x0003U) /* U,D - Fase 7.3 */
#define USB_PROTO_CMD_SET_DATETIME     (0x0004U) /* U,D - Fase 7.3 */
#define USB_PROTO_CMD_START_TEST       (0x0005U) /* U,D - Fase 7.3 */
#define USB_PROTO_CMD_ABORT_TEST       (0x0006U) /* U,D - Fase 7.3 */
#define USB_PROTO_CMD_SET_OPERATOR     (0x0007U) /* U,D - Fase 7.3 */
#define USB_PROTO_CMD_STREAM_START     (0x0010U) /* U,D - Fase 7.4 */
#define USB_PROTO_CMD_STREAM_STOP      (0x0011U) /* U,D - Fase 7.4 */
#define USB_PROTO_CMD_FS_LIST          (0x0020U) /* U,D - Fase 7.5 */
#define USB_PROTO_CMD_FS_STAT          (0x0021U) /* U,D - Fase 7.5 */
#define USB_PROTO_CMD_FS_READ          (0x0022U) /* U,D - Fase 7.5 */
#define USB_PROTO_CMD_FS_CRC           (0x0023U) /* U,D - Fase 7.5 */
#define USB_PROTO_CMD_GET_LOG_TAIL     (0x0030U) /* U,D - Fase 7.4 */
#define USB_PROTO_CMD_AUTH_CHALLENGE   (0x0040U) /* U   - Fase 7.2 */
#define USB_PROTO_CMD_AUTH_RESPONSE    (0x0041U) /* U   - Fase 7.2 */
#define USB_PROTO_CMD_AUTH_LOGOUT      (0x0042U) /* D   - Fase 7.2 */
#define USB_PROTO_CMD_PARAM_LIST       (0x0100U) /* D   - Fase 7.6 */
#define USB_PROTO_CMD_PARAM_GET        (0x0101U) /* D   - Fase 7.6 */
#define USB_PROTO_CMD_PARAM_SET        (0x0102U) /* D   - Fase 7.6 */
#define USB_PROTO_CMD_PARAM_COMMIT     (0x0103U) /* D   - Fase 7.6 */
#define USB_PROTO_CMD_PARAM_REVERT     (0x0104U) /* D   - Fase 7.6 */
#define USB_PROTO_CMD_MANUAL_ENTER     (0x0110U) /* D   - Fase 7.7 */
#define USB_PROTO_CMD_MANUAL_EXIT      (0x0111U) /* D   - Fase 7.7 */
#define USB_PROTO_CMD_MANUAL_SET       (0x0112U) /* D   - Fase 7.7 */
#define USB_PROTO_CMD_MANUAL_HEARTBEAT (0x0113U) /* D   - Fase 7.7 */
#define USB_PROTO_CMD_CAL_START        (0x0120U) /* D   - Fase 7.8 */
#define USB_PROTO_CMD_CAL_POINT        (0x0121U) /* D   - Fase 7.8 */
#define USB_PROTO_CMD_CAL_APPLY        (0x0122U) /* D   - Fase 7.8 */
#define USB_PROTO_CMD_CAL_ABORT        (0x0123U) /* D   - Fase 7.8 */
#define USB_PROTO_CMD_IDENT_TLAG       (0x0130U) /* D   - Fase 7.9 */
#define USB_PROTO_CMD_SELFTEST         (0x0140U) /* D   - Fase 7.9 */
#define USB_PROTO_CMD_GET_DIAG         (0x0150U) /* D   - Fase 7.9 */
#define USB_PROTO_CMD_REBOOT           (0x0160U) /* D   - Fase 7.9 */
#define USB_PROTO_CMD_TESTS_ERASE      (0x0170U) /* D   - 2026-12 (acrescimo ao Apendice A) */

/* Apêndice A: status (1o byte do payload de toda RSP). */
typedef enum {
    USB_PROTO_RSP_OK               = 0,
    USB_PROTO_RSP_CMD_DESCONHECIDO = 1,
    USB_PROTO_RSP_SEM_PERMISSAO    = 2,
    USB_PROTO_RSP_PARAM_INVALIDO   = 3,
    USB_PROTO_RSP_OCUPADO          = 4,
    USB_PROTO_RSP_ESTADO_INVALIDO  = 5,
    USB_PROTO_RSP_ERRO_SD          = 6,
    USB_PROTO_RSP_FORA_DE_FAIXA    = 7,
    USB_PROTO_RSP_NAO_AUTENTICADO  = 8,
    USB_PROTO_RSP_NAO_ENCONTRADO   = 9, /* Fase 7.5: arquivo/diretorio inexistente (acrescimo ao Apendice A) */
    USB_PROTO_RSP_CONFLITO         = 10 /* Fase 7.6: valor coerente sozinho, mas conflita com outro
                                         * parametro (ex.: pulso_min > pulso_max) - acrescimo */
} UsbProtoRspStatus_t;

#define USB_PROTO_DEVICE_ID_FIELD_LEN  (16U)
#define USB_PROTO_FW_VERSION_FIELD_LEN (12U)

/* Snapshot minimo que CMD_GET_STATUS serializa. Quem chama e' quem le
 * SystemRuntime_t/ControlLoop_Get*() de verdade e preenche isto - este
 * modulo nao inclui main.h nem conhece esses tipos, pra ficar testavel no
 * host. */
typedef struct {
    uint8_t  system_state; /* valor numerico de SystemState_t */
    float    pressure_mmhg;
    float    setpoint_mmhg;
    uint8_t  rtc_valid;
    uint8_t  sd_mounted;
    uint8_t  active_error; /* valor numerico de ControlCore_Error_t */
    uint32_t cycle_number;
    /* Sessao em uso na IHM (2026-12): o app mostra a configuracao do
     * equipamento ao conectar. 0 = ainda nao definido. Vem depois dos campos
     * antigos: um app anterior le so' os 17 bytes do inicio. */
    uint16_t operator_id;
    uint16_t participant_id;
    uint8_t  measure;      /* medida da serie, 1..3 */
} UsbProtoStatusSnapshot_t;

/* Fase 7.3: data/hora decodificada de SET_DATETIME (ja' validada pelo
 * dispatch: ano 2000..2099, mes/dia coerentes, h/m/s em faixa). */
typedef struct {
    uint16_t year;
    uint8_t  month;
    uint8_t  day;
    uint8_t  hour;
    uint8_t  minute;
    uint8_t  second;
} UsbProtoDateTime_t;

/* Fase 7.3: acoes de controle. O dispatch so' valida o FORMATO do payload
 * e chama a acao; a decisao "pode neste estado?" (usb_proto_policy.h) e a
 * execucao ficam com quem implementa (Core/App/Usb_Port) — este modulo
 * continua sem conhecer Control_Loop/RTC. Cada acao devolve o status da
 * resposta. Ponteiro NULL (ou ctx->actions NULL) -> OCUPADO. */
typedef struct {
    /* *warn = 1: aceito, mas acima do limiar de alerta (resposta = status + warn u8) */
    UsbProtoRspStatus_t (*set_setpoint)(float setpoint_mmhg, uint8_t *warn);
    UsbProtoRspStatus_t (*set_datetime)(const UsbProtoDateTime_t *dt);
    UsbProtoRspStatus_t (*start_test)(void);
    UsbProtoRspStatus_t (*abort_test)(uint8_t cancel);
    UsbProtoRspStatus_t (*set_operator)(uint16_t operator_id, uint16_t participant_id);
} UsbProtoActions_t;

/* Payloads de requisicao da Fase 7.3 (little-endian, tamanho exato):
 *   SET_SETPOINT : float32 setpoint_mmhg                      (4 B)
 *   SET_DATETIME : u16 ano, u8 mes, dia, hora, min, seg        (7 B)
 *   START_TEST   : vazio                                       (0 B)
 *   ABORT_TEST   : vazio = desinflar (fim normal no plato); u8 1 = cancelar
 *                  (NC07 em qualquer fase). Qualquer payload desinfla.
 *   SET_OPERATOR : u16 operator_id, u16 participant_id         (4 B; 1..9999 cada)
 * Resposta das cinco: so' o byte de status. */
#define USB_PROTO_SET_SETPOINT_LEN  (4U)
#define USB_PROTO_SET_DATETIME_LEN  (7U)
#define USB_PROTO_SET_OPERATOR_LEN  (4U)
#define USB_PROTO_SESSION_ID_MAX    (9999U) /* "OP9999"/"P9999": mesma faixa da IHM */

/* Fase 7.4: uma linha do log em RAM (ultimos eventos/erros, ver
 * StorageTask_GetLogTail) - preenchida por quem implementa get_log_entry. */
#define USB_PROTO_LOG_LEVEL_EVT   (0U)
#define USB_PROTO_LOG_LEVEL_ERR   (1U)
#define USB_PROTO_LOG_LEVEL_AUDIT (2U)
#define USB_PROTO_LOG_CODE_LEN    (5U)  /* "E003" + 0x00 de preenchimento */
#define USB_PROTO_LOG_MSG_MAX     (63U)

typedef struct {
    uint32_t seq;
    uint16_t year;
    uint8_t  month;
    uint8_t  day;
    uint8_t  hour;
    uint8_t  minute;
    uint8_t  second;
    uint8_t  level;     /* USB_PROTO_LOG_LEVEL_* */
    char     code[8];   /* "E003" ou "" */
    char     message[USB_PROTO_LOG_MSG_MAX + 1U];
} UsbProtoLogEntry_t;

/* newest_offset = 0 e' a linha mais recente. Devolve 1 se existe. */
typedef uint8_t (*UsbProtoGetLogEntryFn)(uint32_t newest_offset, UsbProtoLogEntry_t *out);

/* GET_LOG_TAIL (U,D):
 *   requisicao: u8 max_linhas (1..USB_PROTO_LOG_TAIL_MAX), u8 pular (paginacao)
 *   resposta:   status, u8 n, n x linha, da MAIS RECENTE para a mais antiga:
 *               u32 seq, u16 ano, u8 mes, dia, hora, min, seg, u8 nivel,
 *               char codigo[5], u8 tam_msg, msg[tam_msg] (sem terminador)
 * Sessao USER nao recebe linhas de auditoria (sessoes DEV, alteracoes de
 * parametro) - so' eventos e erros; "pular" conta so' as linhas visiveis. */
#define USB_PROTO_LOG_TAIL_MAX    (32U)

/* STREAM_START: requisicao u16 taxa_hz; resposta status + u16 taxa efetiva.
 * USER ate' USB_TELEMETRY_MAX_RATE_USER_HZ, DEV ate' ..._DEV_HZ (acima ->
 * FORA_DE_FAIXA). STREAM_STOP: sem payload. Formato do frame STREAM em
 * usb_telemetry.h. */

/* ---- Fase 7.5: leitura do cartao SD (FS_*), SOMENTE LEITURA ----------
 * Caminhos e permissao por papel: usb_proto_fs.h. Quem acessa o cartao de
 * verdade e' a storageTask (unica dona do FatFS); o dispatch so' chama as
 * UsbProtoFsOps_t injetadas.
 *
 *   FS_LIST  req: u16 inicio (paginacao), caminho
 *            rsp: status, u8 n, u8 mais (1 = ha' mais entradas), n x
 *                 { u8 diretorio, u32 tamanho, u16 data_fat, u16 hora_fat,
 *                   u8 tam_nome, nome }
 *   FS_STAT  req: caminho
 *            rsp: status, u8 diretorio, u32 tamanho, u16 data_fat, u16 hora_fat
 *   FS_READ  req: u32 offset, u16 tamanho (1..USB_PROTO_FS_READ_MAX), caminho
 *            rsp: status, u32 offset, u16 n, n bytes (n < pedido = fim do arquivo)
 *   FS_CRC   req: caminho
 *            rsp: status, u32 tamanho, u32 crc32 (mesmo CRC do frame), sha256[32]
 * data/hora_fat: formato FAT cru (data = (ano-1980)<<9 | mes<<5 | dia,
 * hora = h<<11 | min<<5 | seg/2). Nomes maiores que USB_PROTO_FS_NAME_MAX
 * nao aparecem na listagem (o firmware nunca cria nomes assim). */
#define USB_PROTO_FS_NAME_MAX  (64U)
#define USB_PROTO_FS_LIST_MAX  (12U)    /* 12 x 74 B cabe em 1024 */
#define USB_PROTO_FS_READ_MAX  (1016U)  /* 1024 - status - offset - n, multiplo de 8 */

typedef enum {
    USB_PROTO_FS_OK = 0,
    USB_PROTO_FS_NO_SD,      /* -> ERRO_SD */
    USB_PROTO_FS_NOT_FOUND,  /* -> NAO_ENCONTRADO */
    USB_PROTO_FS_BUSY,       /* storageTask nao respondeu a tempo -> OCUPADO */
    USB_PROTO_FS_IO_ERROR    /* -> ERRO_SD */
} UsbProtoFs_Result_t;

typedef struct {
    uint8_t  is_dir;
    uint32_t size;
    uint16_t fdate;
    uint16_t ftime;
    char     name[USB_PROTO_FS_NAME_MAX + 1U];
} UsbProtoFsEntry_t;

typedef struct {
    UsbProtoFs_Result_t (*list)(const char *path, uint16_t start, UsbProtoFsEntry_t *out,
                                uint8_t max, uint8_t *n, uint8_t *more);
    UsbProtoFs_Result_t (*stat)(const char *path, UsbProtoFsEntry_t *out);
    UsbProtoFs_Result_t (*read)(const char *path, uint32_t offset, uint8_t *dst,
                                uint16_t len, uint16_t *n_read);
    UsbProtoFs_Result_t (*hash)(const char *path, uint32_t *size, uint32_t *crc32,
                                uint8_t sha256[32]);
} UsbProtoFsOps_t;

/* ---- Fase 7.6: tabela de parametros (so' DEV) ----------------------------
 *
 * PARAM_LIST     req: inicio u16
 *                rsp: status, total u16, alterado_nao_salvo u8, n u8, n x {
 *                     id u16, tipo u8 (0=float 1=inteiro), grupo u8,
 *                     min f32, max f32, fabrica f32, valor f32,
 *                     nome_len u8, nome, unid_len u8, unidade }
 *                     ate' USB_PROTO_PARAM_LIST_MAX por pagina
 * PARAM_GET      req: id u16             rsp: status, id u16, valor f32
 * PARAM_SET      req: id u16, valor f32  rsp: status, valor_atual f32
 *                (vale NA HORA para o controle; so' em STANDBY)
 * PARAM_COMMIT   req: -                  rsp: status, seq u32 (grava A/B na EEPROM)
 * PARAM_REVERT   req: modo u8            rsp: status
 *                (0 = descarta o nao salvo; 1 = valores de fabrica, sem gravar)
 * Status: PARAM_INVALIDO (id desconhecido / payload), FORA_DE_FAIXA,
 * CONFLITO, ESTADO_INVALIDO (fora de STANDBY), ERRO_SD reaproveitado como
 * "falha de gravacao" no COMMIT.
 */
/* ---- Fase 7.7: modo manual (so' DEV) ------------------------------------
 *
 * MANUAL_ENTER     req: -                         rsp: status (so' em STANDBY)
 * MANUAL_EXIT      req: -                         rsp: status (fora do manual: OK, nada a fazer)
 * MANUAL_SET       req: bomba_pct u8 (0..100), valvulas u8 (bit0=V1 bit1=V2 bit2=V3, 1=aberta)
 *                                                 rsp: status
 * MANUAL_HEARTBEAT req: -                         rsp: status
 * Todo SET/HEARTBEAT aceito renova o prazo: sem nenhum por 300 ms o
 * equipamento sai sozinho para o estado seguro (supervisao na controlTask).
 * Fora do manual, SET/HEARTBEAT respondem ESTADO_INVALIDO - e' assim que o
 * PC descobre que o manual acabou (pedal, Ajustes na IHM, sobrepressao).
 */
#define USB_PROTO_MANUAL_VALVE_MASK (0x07U)

typedef struct {
    uint8_t (*enter)(void);
    uint8_t (*exit)(void);
    uint8_t (*set)(uint8_t pump_pct, uint8_t valve_mask);
    uint8_t (*heartbeat)(void);
} UsbProtoManualOps_t;

/* ---- Fase 7.8: calibracao completa do sensor (so' DEV) -------------------
 *
 * CAL_START  req: -              rsp: status (STANDBY ou MANUAL; apaga pontos)
 * CAL_POINT  req: ref_mmhg f32   (pressao lida no manometro de referencia)
 *            rsp OK:      status, indice u8, n u8, d_mmhg f32 (diferencial
 *                         bruto), desvio_mmhg f32, leitura_atual_mmhg f32,
 *                         erro_atual_mmhg f32 (leitura - referencia)
 *            rsp OCUPADO: status, desvio_mmhg f32 (pressao ainda variando:
 *                         esperar estabilizar e repetir)
 *            CONFLITO = ponto repetido (< 5 mmHg de outro); FORA_DE_FAIXA =
 *            referencia fora do sensor ou pontos esgotados (8)
 * CAL_APPLY  req: -              rsp: status, resultado u8 (Cal_FitResult_t),
 *                         n u8, escala f32, offset_mmhg f32, residuo_max f32,
 *                         faixa_mmhg f32 - OK = aplicado e gravado; CONFLITO =
 *                         reprovado (resultado diz por que); ERRO_SD = EEPROM
 * CAL_ABORT  req: -              rsp: status
 * Para manter a pressao num ponto, use o modo manual (MANUAL_*): bomba
 * parada e valvulas fechadas, V3 aberta para o manometro.
 */
typedef struct {
    uint8_t index;
    uint8_t n;
    float   d_mmhg;
    float   deviation_mmhg;
    float   reading_mmhg;
    float   error_mmhg;
} UsbProtoCalPoint_t;

typedef struct {
    uint8_t fit_result;
    uint8_t n;
    float   scale;
    float   offset_mmhg;
    float   max_residual_mmhg;
    float   span_mmhg;
} UsbProtoCalApply_t;

typedef struct {
    uint8_t (*start)(void);
    uint8_t (*point)(float ref_mmhg, UsbProtoCalPoint_t *out); /* OCUPADO: out->deviation_mmhg valido */
    uint8_t (*apply)(UsbProtoCalApply_t *out);
    uint8_t (*abort)(void);
} UsbProtoCalOps_t;

/* ---- Fase 7.9: diagnostico (so' DEV) -------------------------------------
 *
 * GET_DIAG  req: -  rsp: status, uptime_ms u32, jitter_max_us u32, boot_rsr u32
 *                   (RCC->RSR), telemetria_descartada u32, heap_livre u32,
 *                   heap_minimo u32, flags u8 (bit0=hard fault no boot anterior,
 *                   bit1=reset por IWDG), fault_pc u32, fault_lr u32, cfsr u32,
 *                   hfsr u32, n u8, n x pilha_livre_palavras u16 (ordem: control,
 *                   safety, input, app, usbProto, storage, ui, audio),
 *                   jitter_max_em_ms u32, exec_max_us u32, jitter_max_estado u8
 * SELFTEST  req: -  rsp: status (ESTADO_INVALIDO fora de STANDBY), falhas u8
 *                   (mascara USB_PROTO_SELFTEST_*; 0 = aprovado), pressao_mmhg f32
 *                   Nao aciona bomba nem valvulas.
 * REBOOT    req: -  rsp: status (ESTADO_INVALIDO fora de STANDBY); o reset vem
 *                   depois da resposta e do registro no log.
 * TESTS_ERASE req: "APAGAR" (6 B ASCII, trava contra envio acidental)
 *             rsp: status (ESTADO_INVALIDO fora de STANDBY, ERRO_SD), arquivos
 *                  apagados u32, ultimo ID mantido u32. Apaga /tests inteiro; os
 *                  logs ficam e o log de auditoria registra o apagamento.
 */
#define USB_PROTO_TESTS_ERASE_CONFIRM     "APAGAR"
#define USB_PROTO_TESTS_ERASE_CONFIRM_LEN (6U)
#define USB_PROTO_DIAG_TASKS        (8U)
#define USB_PROTO_DIAG_RSP_LEN      (68U)
#define USB_PROTO_SELFTEST_SD       (1U << 0)
#define USB_PROTO_SELFTEST_RTC      (1U << 1)
#define USB_PROTO_SELFTEST_EEPROM   (1U << 2)
#define USB_PROTO_SELFTEST_SENSOR   (1U << 3)
#define USB_PROTO_SELFTEST_ZERO     (1U << 4) /* sensor fora de zero com o manguito aberto */

typedef struct {
    uint32_t uptime_ms;
    uint32_t jitter_max_us;
    uint32_t boot_rsr;
    uint32_t telemetry_dropped;
    uint32_t heap_free;
    uint32_t heap_min_free;
    uint8_t  flags;
    uint32_t fault_pc;
    uint32_t fault_lr;
    uint32_t fault_cfsr;
    uint32_t fault_hfsr;
    uint16_t stack_free_words[USB_PROTO_DIAG_TASKS];
    uint32_t jitter_max_at_ms;
    uint32_t exec_max_us;
    uint8_t  jitter_max_state;
} UsbProtoDiag_t;

typedef struct {
    void    (*get)(UsbProtoDiag_t *out);
    uint8_t (*selftest)(uint8_t *fail_mask, float *pressure_mmhg);
    uint8_t (*reboot)(void);
    uint8_t (*erase_tests)(uint32_t *files, uint32_t *last_id);
} UsbProtoDiagOps_t;

#define USB_PROTO_PARAM_LIST_MAX (16U)
#define USB_PROTO_PARAM_NAME_MAX (23U)
#define USB_PROTO_PARAM_UNIT_MAX (7U)

typedef struct {
    uint16_t    id;
    uint8_t     type;
    uint8_t     group;
    float       min;
    float       max;
    float       def;
    float       value;
    const char *name;
    const char *unit;
} UsbProtoParamInfo_t;

/* Retornos uint8_t = UsbProtoRspStatus_t. */
typedef struct {
    uint16_t (*count)(void);
    uint8_t  (*info_at)(uint16_t index, UsbProtoParamInfo_t *out); /* 1 = ok */
    uint8_t  (*is_dirty)(void);
    uint8_t  (*get)(uint16_t id, float *value);
    uint8_t  (*set)(uint16_t id, float value, float *now_value);
    uint8_t  (*commit)(uint32_t *seq);
    uint8_t  (*revert)(uint8_t to_factory);
} UsbProtoParamOps_t;

/* status == NULL -> CMD_GET_STATUS responde OCUPADO (snapshot ainda nao
 * disponivel; nao deveria acontecer em operacao normal, mas evita servir
 * lixo se a task de protocolo rodar antes da primeira atualizacao).
 * device_serial (UID de 96 bits, UID_BASE no H7) e' o "serial" que o HELLO
 * devolve e o "serial" usado no HMAC de AUTH_RESPONSE - mesmo dado, dois
 * usos. auth == NULL -> qualquer coisa que dependa de sessao (HELLO
 * reportar o papel, AUTH_*) responde OCUPADO, mesmo criterio de status. */
typedef struct {
    const UsbProtoStatusSnapshot_t *status;
    const uint8_t *device_serial; /* USB_PROTO_AUTH_SERIAL_LEN (12) bytes */
    UsbProtoAuthSession_t *auth;
    uint32_t now_ms; /* usado por AUTH_CHALLENGE (emissao) e AUTH_RESPONSE (expiracao) */
    const uint8_t *challenge_random; /* USB_PROTO_AUTH_NONCE_LEN (16) bytes "aleatorios"
                                       * injetados pelo chamador - so' usado por AUTH_CHALLENGE */
    const UsbProtoActions_t *actions; /* Fase 7.3 - comandos de controle (setpoint, hora, ensaio, operador) */
    UsbTelemetry_t *telemetry;        /* Fase 7.4 - STREAM_START/STOP (NULL -> OCUPADO) */
    UsbProtoGetLogEntryFn get_log_entry; /* Fase 7.4 - GET_LOG_TAIL (NULL -> OCUPADO) */
    const UsbProtoFsOps_t *fs;        /* Fase 7.5 - FS_* (NULL -> OCUPADO) */
    const UsbProtoParamOps_t *params; /* Fase 7.6 - PARAM_* (NULL -> OCUPADO) */
    const UsbProtoManualOps_t *manual; /* Fase 7.7 - MANUAL_* (NULL -> OCUPADO) */
    const UsbProtoCalOps_t *cal;       /* Fase 7.8 - CAL_* (NULL -> OCUPADO) */
    const UsbProtoDiagOps_t *diag;     /* Fase 7.9 - GET_DIAG/SELFTEST/REBOOT (NULL -> OCUPADO) */
} UsbProtoDispatchCtx_t;

/**
 * @brief Processa um comando e monta o payload de resposta (status no byte 0).
 * @return Numero de bytes escritos em rsp_payload (>=1), ou 0 se rsp_cap for
 *         pequeno demais pra nem o status byte (erro de uso do chamador).
 */
size_t UsbProtoDispatch_Handle(uint16_t cmd,
                                const uint8_t *req_payload, uint16_t req_len,
                                const UsbProtoDispatchCtx_t *ctx,
                                uint8_t *rsp_payload, size_t rsp_cap);

#ifdef __cplusplus
}
#endif

#endif /* USB_PROTO_DISPATCH_H */
