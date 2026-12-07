# 00 — Auditoria do repositório (Fase 0)

> Gerado conforme Parte C / Fase 0 do `Docs/PROMPT_PROJETO_STM32H723_MANGUITO.md`.
> Nenhum arquivo de código foi alterado para produzir este documento.

## Nota sobre nomes de pasta

O prompt-mestre pede uma pasta `docs/` (novos documentos do projeto) distinta de `Docs/`
(já existente, não alterar). No filesystem deste repositório (Windows/NTFS, *case-insensitive*
mas *case-preserving*), `docs/` e `Docs/` são **a mesma pasta** — não é possível ter as duas.
Decisão adotada: os documentos gerados pelo agente ficam em **`Docs/dev/`** (esta subpasta é
nova; nada em `Docs/` fora dela foi tocado). Ajustar as referências do Apêndice F/prompt
mentalmente: `docs/x.md` → `Docs/dev/x.md`.

## 1. Build system e toolchain

- CMake + Ninja + `arm-none-eabi-gcc` (GNU 14.3.1), toolchain file `cmake/gcc-arm-none-eabi.cmake`,
  presets `Debug`/`Release` em `CMakePresets.json`. **Não é CubeIDE** — já migrado para CMake
  (o item "preferir migrar para CMake" da Fase 1 do prompt **já está feito**).
- `.ioc` (`N_PRESSURE.ioc`) presente e é a fonte dos `MX_*_Init()`; código de usuário vive nos
  marcadores `USER CODE BEGIN/END` de `Core/Src/main.c`, `stm32h7xx_it.c`, `stm32h7xx_hal_msp.c` —
  fluxo de regeneração já documentado em `CLAUDE.md`.
- **Build atual (Debug) compila sem erros.** Warnings: apenas 4, todos
  `-Wunused-variable` em `main.c` (variáveis globais do caminho de produção — `g_system_cfg`,
  `g_runtime_data`, `g_last_control_ms`, `g_last_hmi_ms` — não usadas porque
  `APP_MODE_BRINGUP=1` ainda está ativo e o `#else` de produção é código morto).
- **Não há `-Wall -Wextra -Wconversion -Wshadow -Wundef -Wdouble-promotion -Wformat=2 -Werror`**
  configurado em nenhum CMakeLists — são flags exigidas pela Parte A e precisam ser adicionadas
  na Fase 1. Ligar tudo de uma vez no código atual provavelmente vai gerar uma quantidade grande
  de avisos (LVGL/HAL vendorizados inclusive) — decidir se os warnings de `Core/ThirdParty/lvgl`
  e `Drivers/` ficam isentos (`-Wno-error` local) ou se as flags só valem para `Core/App`,
  `Core/Bsp`, `Core/Services`, `Core/Common`.
- `cppcheck --addon=misra`, `clang-tidy` e alvo `make check` **não existem ainda**.
- Uso de memória (Debug, build atual):

  | Região | Usado | Capacidade | % |
  |---|---|---|---|
  | DTCMRAM | 76.760 B | 128 KB | 58,6% |
  | RAM_D1 (AXI SRAM) | 15 KB | 320 KB | 4,7% |
  | RAM_D2 | 0 | 32 KB | 0% |
  | RAM_D3 | 0 | 16 KB | 0% |
  | ITCMRAM | 0 | 64 KB | 0% |
  | FLASH | 389.940 B | 1 MB | 37,2% |

  DTCMRAM já em 58,6% majoritariamente por `.bss`/`.data` (padrão do linker) — folga real para
  pilhas/filas de um RTOS deve ser medida de novo depois de sair do modo bring-up.
- `malloc/free`: nenhuma ocorrência encontrada em código hand-written (LVGL vendorizado também
  não usa heap dinâmico neste projeto — não verificado exaustivamente linha a linha, mas
  `lv_conf.h` deste port não habilita `LV_MEM_CUSTOM`; revisitar na Fase 1/2).

## 2. RTOS

**Não há FreeRTOS nem qualquer RTOS no repositório.** A arquitetura atual é um *super loop*
cooperativo, não-bloqueante, com agendamento por comparação de `HAL_GetTick()` (ver `main.c`,
seção `while(1)`). Isso é uma **divergência grande** em relação à Parte B, seção 3, que assume
FreeRTOS via CMSIS-RTOS2 com 8 tarefas priorizadas. Ver decisão **D1** no Apêndice G adaptado.

## 3. Estado do que existe e funciona

Estrutura de camadas (`App → Services → Bsp → Drivers`, `Common` como folha) já implantada e
documentada em `CLAUDE.md`. Resumo por módulo:

| Módulo | Local | Estado |
|---|---|---|
| Display ST7789 | `Core/Bsp/ST7789` | Driver SPI **por polling** (não DMA ainda), 320×240 landscape, `RAMWR`/`CASET`/`RASET` implementados. Contador de erro de SPI exposto (`ST7789_GetSpiErrorCount`). |
| LVGL v9 | `Core/ThirdParty/lvgl` + `Core/Bsp/LvglPort` | Vendorizado, com 1 patch local documentado (`lv_palette.c`, leitura desalinhada). `lv_port_disp.c` já usa `HAL_SPI_Transmit_DMA` no flush (apesar do driver base do painel ainda ser por polling no bring-up). Só uma tela de teste (arco) existe; nenhuma tela de produto. |
| Encoder | `Core/Bsp/Encoder` | TIM2 em modo encoder de hardware (`TIM_ENCODERMODE_TI1`, only-TI1 — **não é quadratura completa TI12**, ver H1 abaixo), sem filtro de entrada (`IC1Filter=0`, `IC2Filter=0`). Clique curto/longo não confirmados no header rapidamente — a verificar na Fase 2. |
| Pedal | `Core/Bsp/Pedal` | TIM4 input capture, `ICFilter=10` (filtro de hardware ativo), órfão do bring-up atual (só usado no `#else` de produção). Ver H2 (polaridade/borda). |
| Buzzer | `Core/Bsp/Buzzer` | **GPIO bit-bang** (confirma dúvida do Apêndice G item 5: não é PWM de timer nem DAC/I2S) — `Buzzer_Beep(freq_hz, duration_ms)`. Sem suporte a `.wav`; Apêndice B (áudio de boot via PCM) não é viável sem trocar de hardware/abordagem. |
| Sensor de pressão | `Core/Services/ADC_Acq` | ADC2 canal 5 (`PB1`), **entrada analógica de tensão**, resolução 16 bits, oversampling ×4. Não é sensor digital (I2C/SPI) — é um transdutor analógico de saída em tensão de fabricante desconhecido (ver H3). Conversão para kPa/mmHg feita em `ADC_Acq_ConvertPressure` com `offset_kpa`/`scale` (1 ponto, não os 2-3 pontos do Apêndice G/2.9). |
| Malha de controle | `Core/Services/Control_Loop` | PID+feedforward único (sem separação explícita rampa-grossa/aproximação-fina da Parte B seção 2.3) — ver H4. Estados: `IDLE, INFLATING, STABILIZING, STABILIZED, DEFLATING_FAST, LEAK_TEST, CONFIG, FAULT` (FAULT existe no enum mas **nenhum handler o usa** — sem transição automática para lá). V1/V2 usadas para alívio de sobrepressão com pulsos fixos de 1 ms; **V3 nunca é aberta automaticamente** (só via `ControlLoop_SetManualActuators`) — diverge do requisito de segurança "V1+V2+V3 abertas" no estado seguro (ver conflito C1). |
| EEPROM | `Core/Services/EEPROM` (3 camadas: `eeprom.c` genérico → `eeprom_port_stm32_hal.c` → `eeprom_storage_io.c`) | Mapa de endereços com 1 `#define` por campo, `magic`/`layout_version`/`crc32` reservados em `SystemConfig_t`. Endereço I2C do chip é parametrizado (`addr_pins`), não fixo no código — modelo do chip físico não identificado (ver H5). Cópia dupla A/B do Apêndice de segurança da Parte A **não implementada** (só um bloco). |
| HMI/UI | `Core/App/HMI_UI` | Facade (`hmi_ui.c`), grupo de foco do encoder (`hmi_encoder_group.c`), esqueleto de tela principal e de configuração — sem popups, sem menu completo, sem pt-BR ainda (a validar na Fase 6). |
| USB | Só a inicialização CubeMX (`MX_USB_OTG_HS_PCD_Init` + `MX_USB_OTG_HS_HCD_Init` gerados) | Nenhuma classe USB (CDC) implementada. Ver H6/H7 sobre papel real do hardware (device puro vs. dual-role). |
| SD/FatFS | `MX_SDMMC1_SD_Init`, `MX_FATFS_Init`, `Middlewares/Third_Party/FatFs` vendorizado | Inicialização gerada, **nenhum uso de aplicação** (sem `storage_task`, sem gravação de ensaios/logs). Barramento já configurado 4-bit. |
| RTC | — | **Não configurado no `.ioc`.** Nenhum `RTC.*`, `LSE`, `VBAT` encontrado. Bloco de segurança "nunca rodar ensaio com RTC inválido" não tem RTC para validar ainda — ver H8/D2. |
| Fault manager / auditoria / hash chain / rastreabilidade | — | Não existem. |
| Simulador de planta / testes de host / apps de PC / protocolo USB | — | Não existem (`pc/`, `tools/`, `test/` não existem no repo). |

## 4. `Docs/` (especificação de logs) — extração de campos

Arquivo-fonte: `Docs/Trilha eletrônica de auditoria e rastreabilidade dos ciclos pneumáticos.md`
(ver `Docs/dev/formato-logs.md` para a especificação de campos extraída e o mapeamento para o
Apêndice C/D do prompt-mestre).

**Conflitos entre `Docs/` (fonte primária, conforme instrução da Parte B) e o prompt-mestre:**

- **C1 — Nomenclatura de campos diverge**: `Docs/` usa `ID000001` (6 dígitos, prefixo `ID`),
  `P001` (participante/paciente), `C1/C2/C3` (ciclo), `NC00..NC08` (não-conformidade). O prompt-mestre
  (Apêndice C/D) usa `T00000123` para arquivos de ensaio e `E00x` para erros de firmware —
  **são coisas diferentes**: `NC0x` é resultado clínico do ciclo (conformidade), `E0xx` é erro
  técnico do equipamento. Proposta: manter ambos, sem fundir — um ensaio pode ser tecnicamente
  bem-sucedido (`E000`/sem erro) e ainda assim `Não conforme` (`NC01..NC08`) por critério clínico
  de tolerância. **Precisa confirmação (pergunta P1 no Apêndice G).**
- **C2 — Limites operacionais**: `Docs/` já define limites concretos (overshoot ≤105% do alvo,
  banda ±2% no platô, insuflação ≤10 s, platô ≤10 s, esvaziamento 1–2 s, residual <5 mmHg) que
  substituem boa parte dos "a definir" do Apêndice E do prompt-mestre. Adotados como valores
  iniciais da fase piloto (a tabela do `Docs/` já avisa que são preliminares).
- **C3 — Identificador do participante**: `Docs/` pede `P001, P002...` (pseudonimizado) — mais
  simples que o "operador" do prompt-mestre (cadastro de operador do menu de configuração).
  São conceitos diferentes: **operador** (quem opera o equipamento) vs. **participante/paciente**
  (sujeito do ensaio) — o prompt-mestre não distingue os dois claramente. Precisa confirmação (P2).
- **C4 — Estado seguro do firmware não abre V3** (ver seção 3, linha Control_Loop) enquanto a
  Parte A exige "V1+V2+V3 abertas" no estado seguro. Isso é uma contradição **dentro do próprio
  hardware/uso**: V3 é compartilhada com a porta do manômetro de calibração (uso manual/DEV) — abri-la
  automaticamente em qualquer falha poderia interferir num ensaio de calibração em andamento.
  Precisa decisão (D3).

## 5. Decisões (resolvidas em 2026-09-19)

- **D1 — RTOS: decidido FreeRTOS (CMSIS-RTOS2), estático, sem heap.** Motivo do bare-metal
  anterior (RAM escassa no MCU antigo) não se aplica mais: o H723 tem DTCMRAM (128 KB) + AXI SRAM
  (320 KB) + SRAM D2 (32 KB) + SRAM D3 (16 KB) ≈ 496 KB de RAM utilizável, muito acima do que um
  punhado de tarefas com pilhas estáticas de algumas centenas de bytes a poucos KB cada vai
  consumir. Recomendação mantida e adotada: um RTOS com escalonamento por prioridade **facilita**,
  não dificulta, a garantia do loop de controle de 1 ms determinístico (ele fica sempre a maior
  prioridade e preempta UI/USB/SD automaticamente), o que é mais difícil de garantir à mão num
  super loop cooperativo conforme mais tarefas (USB, SD, áudio, IHM) forem entrando. Migração deve
  ser feita como fase isolada, com o mesmo padrão incremental de bring-up já usado neste
  repositório (`BRINGUP_ENABLE_*`) — subir tarefa por tarefa, medindo jitter do controle
  (`DWT->CYCCNT`) antes/depois de cada uma entrar.
- **D2 — RTC**: confirmado pelo usuário — cristal de 32,768 kHz e bateria/backup existem no
  hardware físico, só falta habilitar no `.ioc`. Instruções exatas de configuração no STM32CubeMX
  entregues ao usuário fora deste documento (ver conversa) — a fazer manualmente na GUI do CubeMX
  e regenerar o projeto (fluxo já documentado em `CLAUDE.md`).
- **D3 — Papel de V3 no estado seguro**: **implementado.** `Core/Services/Control_Loop` ganhou um
  handler real para `SYSTEM_STATE_FAULT` (antes era um caso vazio no switch, nunca atingível) e a
  função pública `ControlLoop_EnterFaultState()`, que abre V1+V2+V3 e zera a bomba imediatamente.
  Critério de "mais claro/fácil manutenção": um único ponto de entrada para o estado seguro,
  chamado por qualquer detector de falha futuro (Fases 3/4: sobrepressão, sensor inválido,
  timeout, watchdog, heartbeat perdido), em vez de cada detector mexer em válvulas/bomba
  diretamente. **Ainda não há nada que chame `ControlLoop_EnterFaultState()`** — a lógica de
  detecção de falhas (P_MAX_ABS, validação de sensor, timeouts) é trabalho da Fase 3/4. Mudança
  não verificada em bancada (regra de segurança do `CLAUDE.md`) — só compilada.
- **D4 — Estrutura de pastas**: confirmado reaproveitar a estrutura atual
  (`Core/App`, `Core/Bsp`, `Core/Services`, `Core/Common`, `Core/ThirdParty`) em vez do layout
  literal do Apêndice F. Ver mapeamento na seção 6.
- **D5 — MISRA/flags de warning**: **implementado em 2026-09-19.** `-Wextra -Wconversion -Wshadow
  -Wundef -Wdouble-promotion -Wformat=2 -Werror` agora se aplicam a **todo** `Core/App`,
  `Core/Bsp` e `Core/Services` (confirmados limpos de uma vez, não precisou ir módulo a módulo —
  só 16 avisos no total, todos truncamentos triviais já corrigidos com casts explícitos em
  `st7789.c`, `lv_port_disp.c`, `lv_port_indev.c` e `ui_config_screen.c`). `Drivers/` e
  `Core/ThirdParty/lvgl` ficam de fora via `set_property(TARGET stm32cubemx PROPERTY SYSTEM TRUE)`
  e `target_include_directories(... SYSTEM ...)` para o include do LVGL — ambos vivem só no
  `CMakeLists.txt` raiz (não regenerado pelo CubeMX), então sobrevivem a `cmake --preset` de novo
  a qualquer momento. cppcheck/clang-tidy (`make check`) ainda não configurados — próximo passo
  de qualidade estática, não bloqueante.

## 5.1 Política de uso das RAMs do H723 (decidida com o usuário)

O H723 tem 5 regiões de RAM utilizáveis, com características diferentes de latência e
acessibilidade por DMA. Política adotada para as próximas fases (nenhum código foi alterado para
isto agora — vale para o que for criado a partir da Fase 1 em diante):

| Região | Tamanho | Latência p/ CPU | Acessível por DMA | Uso definido |
|---|---|---|---|---|
| **DTCMRAM** | 128 KB | mais rápida (0 wait-state, local ao core) | **Não** (DMA1/DMA2/MDMA não alcançam) | Default do linker (`.data`/`.bss`) — variáveis globais, `SystemConfig_t`/`SystemRuntime_t`, estado do PID/máquina de estados, pilhas de tarefas do RTOS (quando D1 for implementado). Tudo que é só lido/escrito pela CPU no hot-path de 1 ms. |
| **RAM_D1 (AXI SRAM)** | 320 KB | rápida, cacheável | **Sim** (DMA1/DMA2/MDMA) | Já é o destino do macro `DMA_BUFFER` existente (`system_types.h`). Buffers grandes/streaming: linhas/frames do LVGL, buffer duplo da animação de boot, buffers de transmissão SPI do display. |
| **RAM_D2 (SRAM1-3)** | 32 KB | rápida | **Sim** (DMA1/DMA2, mesma malha que D1) | Segunda região de DMA — usar quando D1 estiver sob pressão de outro periférico simultâneo (ex.: separar buffer do ADC/curva de pressão do ensaio, que é escrita continuamente, do buffer do display, que é rajada). Também um candidato natural para buffers do SDMMC/USB quando esses forem implementados (Fases 5/7), para não competir com o tráfego de vídeo. |
| **RAM_D3 (SRAM4)** | 16 KB | rápida | Só por BDMA (periféricos do domínio D3: LPUART1, SPI6, I2C4, ADC3 — nenhum usado neste projeto hoje) | Não é utilizável por DMA1/DMA2/SDMMC/SPI1/ADC2 deste projeto. Reservar para dados só-CPU de baixa prioridade que aliviam a DTCM (ex.: buffers de montagem de linha de log antes de ir para a fila da `storage_task`), não para nada que precise de DMA. |
| **ITCMRAM** | 64 KB | mais rápida para **código** (fetch de instrução, 0% usado hoje) | N/A (é para código, não dado) | Reservar para as funções mais quentes/críticas de latência: a ISR/função de 1 ms do loop de controle, `run_pid_iteration()`, `set_pump_power()`/`set_valves()`, e o handler de hard fault — via atributo de seção do linker, quando a Fase 3/4 (medição de jitter) mostrar que compensa. Não fazer isso agora sem medir primeiro (o ART cache da flash já entrega desempenho parecido para código pequeno e quente). |

Os macros de seção (`RAM_D2_BUFFER`, `RAM_D3_BUFFER`, atributo de função para ITCM) ainda não
existem em `system_types.h`/no linker script — serão adicionados quando o primeiro buffer real que
precisa de cada região for criado (Fases 5-7), seguindo o mesmo padrão do `DMA_BUFFER` já
existente, para não introduzir infraestrutura sem uso imediato.

## 5.2 Progresso da Fase 1 (2026-09-19)

- **`pc/`, `tools/`, `test/`**: criados com `README.md` explicando o que cada um vai conter e em
  qual fase, sem código ainda (dependem de fases posteriores — protocolo USB para `pc/`,
  simulador/desacoplamento da HAL para `test/`).
- **`Core/Bsp/Port` (novo módulo)**: `port_dwt.h/.c` — contador de ciclos de CPU
  (`DWT->CYCCNT`), para medir jitter do loop de controle e latência pedal→válvula nas Fases 3/4.
  Inicializado em `main()` (`PortDWT_Init()`), sem uso ainda (só disponibilidade).
- **`Core/Services/Fault_Manager` (novo módulo)**: captura de `HardFault` via
  `stm32h7xx_it.c` (trampolim em assembly que extrai o quadro de exceção empilhado) +
  persistência em registradores de backup do RTC (`RTC->BKPxR`, equivalente do H7 à "backup
  SRAM/TAMP" citada na Fase 1 do prompt de projeto — sobrevivem a reset enquanto o VBAT estiver
  presente). No próximo boot, `FaultManager_Init()` consome o registro pendente e a causa de reset
  (`IWDG`/etc. via `RCC->RSR`). `FaultManager_ForceHardFault()` existe para o teste de bancada do
  critério de aceitação ("hard fault forçado é registrado e sobrevive ao reset") — **não é chamado
  em lugar nenhum por padrão**, só deve ser invocado manualmente para esse teste. Ninguém ainda
  consome `FaultManager_GetLastFault()` (sem storage/IHM de erro implementados — Fases 5/6).
- **Bug corrigido no `MX_RTC_Init()` gerado pelo CubeMX**: o código gerado chama
  `HAL_RTC_SetTime`/`SetDate` incondicionalmente a cada boot, com hora fixa (`00:00:00, 01/01`) —
  sem correção, o calendário seria resetado a cada ligamento mesmo com VBAT presente. Corrigido
  usando os marcadores `USER CODE BEGIN/END Check_RTC_BKUP` e `RTC_Init 2` (sobrevive a
  regeneração): grava um magic em `RTC_BKP_DR13` na primeira vez e pula o `SetTime`/`SetDate` nos
  boots seguintes se o magic já estiver lá. Isto é um problema conhecido de todo projeto CubeMX
  com RTC — não específico deste projeto.
- **D3 implementado** (ver seção 5): `ControlLoop_EnterFaultState()` em `Core/Services/Control_Loop`.
- **Flags de warning por módulo** (D5, ver seção 5): implementado.
- Build confirmado limpo (`cmake --build --preset Debug`) depois de cada mudança acima.

**Migração para FreeRTOS (D1) — implementada em 2026-09-19.** CMSIS-RTOS2, alocação estática
(`SUPPORT_STATIC_ALLOCATION=1`; `SUPPORT_DYNAMIC_ALLOCATION` ficou `1` também — ver ressalva
abaixo), 8 tarefas conforme a tabela da Parte B seção 3, timebase do HAL movido de SysTick para
TIM6 (SysTick pertence ao kernel agora), prioridades de NVIC redistribuídas (nada mais em
prioridade 0 exceto TIM6, que não chama API do RTOS). O clock do sistema também mudou nesta
regeneração — **de HSI para HSE** (cristal em `PH0`/`PH1`, confirmado existir fisicamente pelo
usuário), agora rodando a 550 MHz (o máximo nominal do H723 em VOS0) em vez dos 544 MHz
anteriores; `TIM3.Prescaler`/`Period` recalculados para manter exatos 20 kHz de PWM do motor com o
novo clock. A lógica do super loop cooperativo foi migrada para as tarefas correspondentes
(`StartInputTask`, `StartUiTask`, `StartSafetyTask` com conteúdo real; `StartControlTask`/
`StartAppTask` com o código de produção atrás de `#if !APP_MODE_BRINGUP` mas ainda inertes, já que
`ControlLoop_Init`/`HMI_Init` não rodam em bring-up; `StartUsbProtoTask`/`StartStorageTask`/
`StartAudioTask` vazias, aguardando suas fases). `vApplicationStackOverflowHook` chama
`NVIC_SystemReset()` em vez de ficar vazio. Build limpo confirmado do zero.

**Ressalvas conhecidas, não bloqueantes:**
- `configSUPPORT_DYNAMIC_ALLOCATION` ficou `1` (não `0` como o ideal para a regra "sem malloc" da
  Parte A) — o CubeMX linkou `heap_4.c` e reservou 15 KB de heap. Nenhum código nosso usa alocação
  dinâmica (todas as 8 tarefas são `Static`), mas nada impede alguém de introduzir
  `xTaskCreate`/`pvPortMalloc` sem perceber. Revisitar quando o resto dos objetos do RTOS
  (mutexes, filas — nenhum criado ainda) também estiver todo estático.
- **DTCMRAM subiu para 83,4%** (109 KB de 128 KB) com as 8 pilhas de tarefa (~11,7 KB) + heap do
  FreeRTOS (15 KB) + variáveis de bring-up. Ainda cabe, mas a folga ficou pequena — medir de novo
  a cada fase que adicionar buffers grandes (ver política de RAM na seção 5.1); se apertar,
  candidatos a cortar primeiro são o heap do FreeRTOS (se `SUPPORT_DYNAMIC_ALLOCATION` virar `0`)
  e o tamanho da pilha da `uiTask` (1024 *words* = 4 KB, a maior de todas).
- Os ramos de bring-up "desenho cru" (`BRINGUP_ENABLE_LVGL=0`: barra acompanhando o encoder,
  ciclo de cores sólidas) não foram portados para as tarefas — só o caminho atualmente ativo
  (LVGL=1) foi migrado. Reativar aqueles exigiria portar esse desenho para `StartUiTask`/
  `StartInputTask` também (é pouco código, só não foi prioridade agora).
- `safetyTask` alimenta o IWDG incondicionalmente a cada 1 ms (mesmo comportamento de antes) —
  ainda não faz o check-in das tarefas críticas antes de alimentar, como a Parte B pede. Fica para
  quando as tarefas tiverem algo real para checar.

**Bugs encontrados e corrigidos no primeiro flash real (2026-09-19):**
- **Flash latency**: `FLASH_LATENCY_3` (herdado de antes, nunca testado em hardware de verdade)
  causava `IBUSERR` (bus fault de instrução) a ~275 MHz de HCLK. Corrigido via CubeMX (Clock
  Configuration recalculou o valor correto) — não é algo que se corrige no código, já que essa
  chamada é gerada fora de marcadores `USER CODE`.
- **SDMMC1 clock**: também precisou de ajuste de velocidade (mencionado pelo usuário como a causa
  raiz do boot-loop; corrigido junto com o item acima no CubeMX).
- **Buzzer mudo**: `Buzzer_Beep()` continuava escrevendo direto no GPIO de `PC7` via
  `HAL_GPIO_WritePin`, mas `PC7` virou `TIM8_CH2` (função alternada) quando configuramos o PWM do
  buzzer — escrita em GPIO não tem efeito nenhum com o pino em modo AF. Reescrito
  `Core/Bsp/Buzzer` para gerar o tom por PWM de hardware de verdade (recalcula `PSC`/`ARR` do
  TIM8 por chamada, já que a frequência varia; usa `osDelay` em vez de busy-wait bloqueante).
  `Buzzer_Init()` agora recebe o handle do timer (`&htim8`), mesmo padrão de `Encoder_Init`.
- **LVGL travado (gauge não atualiza)**: a troca do timebase do HAL de `SysTick` para `TIM6`
  (necessária pro FreeRTOS) fez o CubeMX **remover a função `SysTick_Handler()` inteira** de
  `stm32h7xx_it.c` — o `lv_tick_inc(1)` que vivia dentro dela (num marcador `USER CODE`) foi
  embora junto, órfão, porque a função-mãe deixou de existir (isso não é preservado em lugar
  nenhum quando uma função CubeMX inteira some do template). Sem tick, o LVGL nunca via o tempo
  passar — desenhava uma vez e travava (nem input nem redraw). Corrigido chamando
  `lv_tick_inc(TASK_LVGL_HANDLER_PERIOD_MS)` direto na `StartUiTask` antes de `lv_timer_handler()`,
  já que essa tarefa sabe exatamente o intervalo (`osDelay`) entre chamadas — não depende mais de
  qual IRQ o CubeMX usar para o timebase.

**Placa "morta" / debug sem conexão (2026-09-20) — fonte de alimentação do núcleo trocada para
bypass:** uma regeneração do CubeMX mudou `RCC.SupplySource` de `PWR_LDO_SUPPLY` (baseline) para
`PWR_EXTERNAL_SOURCE_SUPPLY`, e `SystemClock_Config()` passou a chamar
`HAL_PWREx_ConfigSupply(PWR_EXTERNAL_SOURCE_SUPPLY)`. Isso desliga o LDO interno; como esta placa
(H723VGT6, LQFP100, sem SMPS) alimenta o núcleo pelo LDO, o chip perde a tensão de núcleo assim que
essa linha executa — o GDB server "perdia o alvo" no `cont`. O bit de supply só é limpo por
power-on-reset (não por NRST), então a placa continua morta até cortar **toda** a alimentação.
Corrigido nos três lugares (`.ioc`, `main.c`, `cmake/stm32cubemx/CMakeLists.txt`) e adicionada uma
trava `#error` em `main.c` (marcador `USER CODE BEGIN PD`, sobrevive à regeneração) que derruba o
build se `USE_PWR_EXTERNAL_SOURCE_SUPPLY`/`USE_PWR_DIRECT_SMPS_SUPPLY` voltar a ser definido.
**Atualização (2026-09-20):** com o LDO restaurado, o usuário reporta 550 MHz estável, sem os
`IBUSERR` (que a 400 MHz só aparecia ao mexer no encoder, isto é, sob carga) — o padrão
"erros de barramento erráticos, sensíveis a clock e carga" é coerente com tensão de núcleo instável
por bypass do LDO. Hipótese de latência de flash descartada (o CubeMX calcula sozinho: 3 WS a
275 MHz, 2 WS a 200 MHz). **Buzzer uma oitava acima**: `Buzzer_Beep` assumia clock do TIM8 =
`SystemCoreClock/2` (válido só com AHB÷2 e APB2÷2); corrigido para ler o clock real do timer no
RCC (`get_tim8_kernel_clock_hz()`), independente dos divisores. Observação: o `main.c` visto em
disco nesta data tinha PLL `M=32/N=129/P=2`, VOS2, divisores ÷1 e `FLASH_LATENCY_1` — inconsistente
com 550 MHz (VCO de entrada ≈0,78 MHz, fora da faixa) — conferir a aba Clock Configuration antes
de gerar/gravar. `TIM3.Period` só dá 20 kHz exatos com clock de timer de 275 MHz (Period 13750);
em outro clock, Period = clock_do_timer / 20000.

**PROBLEMA ABERTO — HardFault `IMPRECISERR` no desenho do arco LVGL (2026-09-20):** ao mexer no
encoder, `uiTask` caía em `circ_calc_aa4` (`lv_draw_sw_mask.c`, LVGL 9.0.0) com bus fault imprecise.
Descartado com medições: estouro de pilha (`uiTask` ≥ 896 B livres de 4096) e esgotamento do heap
do LVGL (`max_used` 7 KB de 63 KB, 1 bloco livre). Como o erro é de **escrita bufferizada**, o M7
não dá o endereço (BFAR inválido) e a instrução apontada é irrelevante. Contramedida de diagnóstico
em `main()` (só builds Debug): `SCnSCB->ACTLR |= (1<<1)` (DISDEFWBUF, desliga o write buffer no mapa
de memória padrão) — com ela o erro **deixou de ocorrer**, o que indica sensibilidade a
ordenação/temporização de escritas, **mas não prova correção** (pode só estar mascarado, e Release
não tem a contramedida). Suspeitas ainda não confirmadas: escrita em RAM sem ECC inicializado
(AXI SRAM `.dma_buffer`, RAMECC), coerência D-Cache/DMA no `disp_flush`, bug do LVGL 9.0.0. Se o
erro voltar: remover a contramedida, reproduzir e ler `RAMECC1/2/3_MxSR/MxFAR` (registradores de
endereço de falha ECC). Instrumentação permanente disponível no Live Watch: `g_task_stack_free_bytes[]`
e `g_lv_mem`.

**Lição para próximas regenerações do CubeMX**: sempre que uma mudança no `.ioc` **remove uma
função de IRQ inteira** de `stm32h7xx_it.c` (não só edita, mas apaga a função), qualquer código
dentro dos marcadores `USER CODE` daquela função é perdido silenciosamente — não aparece como
erro de compilação nem warning. Vale conferir manualmente o diff de `stm32h7xx_it.c` depois de
qualquer regeneração que mexa em clock/timebase/modo de periférico.

**Fechamento da Fase 1 (2026-09-20):**
- **Supervisor de watchdog** (`Core/Services/Supervisor`, novo): o IWDG só é alimentado, a cada
  janela de 100 ms, se as tarefas críticas (`control`, `input`, `app`) fizeram check-in
  (`Supervisor_CheckIn()`, atômico, sem mutex). UI/USB/storage/audio ficam de fora de propósito
  (falha delas não pode derrubar o controle). Estado no Live Watch: `g_supervisor_last_mask`,
  `g_supervisor_missed_windows`. Substitui a alimentação incondicional a cada 1 ms.
- **Teste de bancada do Fault_Manager**: `FAULT_TEST_FORCE_HARDFAULT_MS` em `main.c` (0 = desligado).
  Com N > 0 força um HardFault N ms após o boot; no boot seguinte `g_boot_fault_pending`/
  `g_boot_fault_record` trazem o registro (r0–r3, r12, lr, pc, psr, CFSR, HFSR, MMFAR, BFAR) e o
  `appTask` toca 3 bipes graves. **Ainda não executado em hardware** — é o critério de aceitação
  "hard fault forçado é registrado e sobrevive ao reset".
- **Alvos CMake**: `size` (uso por seção) e `check` (análise estática com `-fanalyzer` do GCC 14
  sobre `Core/App`, `Core/Bsp`, `Core/Services`, com os mesmos warnings estritos + `-Werror`).
  `cppcheck`/`clang-tidy` **não estão instalados** neste ambiente; a análise MISRA
  (`cppcheck --addon=misra`) fica pendente até instalar. `check` achou 1 problema real
  (`FaultManager_ForceHardFault` terminava num laço infinito, CWE-835) — corrigido.
  **Não** há alvo `flash`: `CLAUDE.md` documenta que o flashing é pela extensão STM32Cube do VS
  Code, sem CLI no repositório.
- **Zero warnings** no build completo (Debug e Release). Os 2 avisos de `main.c` (variáveis só do
  caminho de produção) foram resolvidos com `#if !APP_MODE_BRINGUP`; o de `stm32h7xx_hal_msp.c`
  (código do CubeMX, contador USB dual-role) é silenciado só nesse arquivo pelo `CMakeLists.txt`.
- **Tabela de interrupções**: `Docs/dev/irq.md` (nova).
- **Memória (Debug, 550→400 MHz irrelevante para tamanho)**: Flash 423.664 B (40,4%), DTCMRAM
  110.032 B (83,95%), RAM_D1 15 KB (4,7%), ITCM/D2/D3 0. Release (`-Os`): Flash 219.216 B (20,9%),
  DTCMRAM 109.944 B. DTCM segue apertada — folga possível: heap do FreeRTOS (15 KB, sem uso), buffers
  do LVGL.

**Pendências da Fase 1 que dependem de você / do hardware:**
1. Rodar o teste do Fault_Manager (`FAULT_TEST_FORCE_HARDFAULT_MS` > 0) e confirmar o registro após o reset.
2. Decidir sobre o problema aberto do `IMPRECISERR` (seção acima) — `DISDEFWBUF` está só em Debug.
3. "Hello" por SWO/UART (critério de aceitação) — só se o SWO (PB3) estiver ligado no seu conector de debug; não implementado.
4. Instalar `cppcheck` (com addon MISRA) se quiser o relatório MISRA em `Docs/dev/qualidade/`.

## 6. Proposta de estrutura de pastas (reaproveitando o que já existe)

Não renomear o que já funciona; mapear o vocabulário do prompt-mestre para os nomes atuais e só
criar o que falta:

```
/CLAUDE.md                          (já existe)
/README.md                          (não existe — criar na Fase 1/10)
/Docs/                              (já existe — NÃO alterar arquivos-raiz)
/Docs/dev/                          (novo — auditoria, hardware, protocolo, formatos, bancada)
/Core/
  App/HMI_UI/                       (= "ui/" do Apêndice F)
  App/{control_app, bench}/         (novo — orquestração de ensaio / modo bancada; = "app/" restante)
  Services/{Control_Loop,ADC_Acq,EEPROM,...}/   (= "services/")
  Services/{storage,logger,audit_hash,usb_proto,fault_manager,supervisor}/  (novo, Fases 5/7)
  Bsp/{ST7789,Encoder,Buzzer,Pedal,LvglPort,...}/  (= "drivers/" + parte de "port/")
  Common/                           (tipos de domínio compartilhados — sem equivalente direto no Apêndice F, mantém como está)
  ThirdParty/{lvgl,fatfs,...}/      (= "third_party/"; FreeRTOS entraria aqui se D1 for "sim")
/pc/{core,app_user,app_dev,tests}   (novo, Fases 8/9)
/tools/{sim,make_bootanim.py,...}   (novo, Fases 3/6)
/test/                              (novo — testes de host, Fase 1+)
```

`port/` (clock, MPU, cache, NVIC, DWT, fault_manager) do Apêndice F ainda não existe como módulo
próprio — hoje esse código vive espalhado em `main.c`/`stm32h7xx_it.c`. Extrair para
`Core/Bsp/Port` (ou `Core/App/Port`, a definir) é trabalho da Fase 1.

## 7. Informações de hardware que faltam

Ver lista completa e marcações `TODO(HW)` em `Docs/dev/hardware.md`. Resumo dos pontos que
bloqueiam decisões de firmware:

- H1: Encoder configurado só com `TI1` (`TIM_ENCODERMODE_TI1`) — typo/decisão consciente de usar
  só 1 canal (metade da resolução de um encoder de quadratura completo)? Confirmar circuito do
  encoder rotativo (tem 2 canais A/B conectados de fato?).
- H2: Polaridade/borda do pedal (`PEDAL_Pin`, TIM4 IC1, `TIM_INPUTCHANNELPOLARITY_RISING`) — pedal
  é normalmente aberto ou fechado no repouso?
- H3: Modelo/fabricante do sensor de pressão (`PRESSURE_SENSOR_Pin`/`PB1`, ADC2_INP5) — faixa de
  pressão, tensão de saída, linearidade, se é ratiométrico à alimentação.
- H4: Válvulas V1/V2/V3 — NA ou NF? Comportamento do driver de potência (transistor/relé) quando o
  GPIO está em reset/tri-state (antes do `MX_GPIO_Init` rodar) — o código atual escreve nível LOW
  como "aberto" (`set_valves` inverte o sinal); preciso confirmar isso bate com o esquema.
- H5: Modelo do chip EEPROM I2C (endereço passado como parâmetro, não fixo no código) e se há
  segundo chip para cópia A/B redundante.
- H6/H7: PHY USB (embutido FS, confirmado pelo `.ioc`) e propósito real dos pinos `EN_VBUS`/`OC_USB`
  (sugerem uma chave de VBUS com sensor de sobrecorrente — típica de porta **host**, não de
  dispositivo). O prompt-mestre assume "equipamento é USB Device" — confirmar se o hardware físico
  tem essa capacidade de host por outro motivo (ex.: leitor USB auxiliar) ou se é resquício de
  protótipo e pode ser ignorado.
- H8: Existência física de cristal LSE (32,768 kHz) e bateria/supercap de RTC (`VBAT`) na placa —
  não aparecem no `.ioc` atual.
- H9: Resistores CC1/CC2 do conector USB-C (5,1 kΩ para GND, obrigatórios para o host reconhecer
  o dispositivo) — não verificável pelo `.ioc` (é analógico/passivo), preciso do esquemático.

## 8. Riscos

- **Reescrever a malha de controle do zero** (rampa grossa + aproximação fina do Apêndice
  Parte B 2.3) joga fora um PID que já funciona em bring-up parcial — precisa ser feito no
  simulador (Fase 3) antes de tocar no hardware, para não regredir o que já está validado.
- **Migração para FreeRTOS** (se D1 = sim) é a mudança de maior risco do projeto: toca em todos
  os módulos, todas as ISRs, temporização de PWM/válvulas e o watchdog. Deve ser isolada em sua
  própria fase com bring-up incremental (mesmo padrão de `APP_MODE_BRINGUP`/`BRINGUP_ENABLE_*`
  já usado neste repositório).
- **RTC ausente**: qualquer requisito de auditoria que dependa de timestamp confiável fica bloqueado
  até H8 ser respondido e o hardware (se existir o cristal/bateria) ser configurado no `.ioc`.
- **DTCMRAM já em 58,6%** no bring-up atual — pouca folga visível antes de somar pilhas de RTOS,
  buffers de ensaio em RAM e buffers de streaming da animação de boot. Vai precisar de medição
  cuidadosa por fase (`arm-none-eabi-size`, já disponível).
- **Buzzer é GPIO bit-bang**, não PWM/DAC — o plano de áudio de boot via `.wav` (Apêndice B) não é
  viável sem trocar de hardware ou aceitar apenas tons sintéticos (que já é o padrão descrito como
  fallback no próprio Apêndice B).
- **Confusão de nomes `docs/` vs `Docs/`** no filesystem Windows deste projeto — resolvida nesta
  auditoria (seção "Nota sobre nomes de pasta"), mas qualquer instrução futura que cite `docs/`
  literalmente deve ser lida como `Docs/dev/`.

## 9. Critério de aceitação desta fase

- [x] Nenhum arquivo de código alterado (só arquivos novos em `Docs/dev/`).
- [x] `docs/hardware.md` → `Docs/dev/hardware.md` entregue.
- [x] `docs/formato-logs.md` → `Docs/dev/formato-logs.md` entregue.
- [x] Proposta de arquitetura (seção 6).
- [x] Lista de perguntas/decisões objetivas (seção 5, D1–D5) e conflitos (seção 4, C1–C4).

**Aguardando sua aprovação antes de iniciar a Fase 1.**

## Fase 2 — progresso

### 2.1 Sensor de pressao (2026-09-20) — codigo pronto, AGUARDA validacao em bancada
- **Bug encontrado**: ADC2 estava em software-start + DMA one-shot e `ADC_Acq_Init` disparava uma unica
  conversao; `ADC_Acq_Update` filtrava sempre o mesmo valor. Corrigido: TIM15 (PSC 274, ARR 999 = 1 kHz)
  -> TRGO -> ADC2 (borda de subida), DMA circular de 16 amostras (`ADC_ACQ_DMA_SAMPLES`, 32 B em RAM_D1).
- `Core/Services/Pressure_Core` (C puro, sem HAL): contagens -> kPa, baseline atmosferico, calibracao
  (offset/escala + `PressureCore_CalibrateTwoPoint`), flags `OUT_OF_RANGE` (<0.10 V ou >4.90 V no sensor)
  e `STUCK` (500 blocos com pico-a-pico 0). `ADC_Acq` so' cuida de ADC/DMA/cache e alimenta o core.
- Teste de host: `bash test/host/run.sh` (gcc MSYS2 em `C:\msys64\ucrt64\bin`; sem sanitizers no MinGW).
- Bring-up: `BRINGUP_ENABLE_PRESSURE` em `main.c`; Live Watch em `g_pressure_diag`
  (`pressure_kpa`, `last_p2p_counts` = ruido, `flags`).
- Pendente (bancada): medir e documentar o ruido em repouso; calibrar 2 pontos com o manometro em V3.
- Encoder H1: decisao do usuario = TI1 (mantido).
- **Achado de hardware (2026-09-20):** ADC lia 65535 fixo. Causa: pino **VREF+ flutuando (0,32 V)**, sem ligacao
  ao VDDA (3,26 V); VREFBUF fica desligado no reset. Correcao: VREF+ ligado ao VDDA na placa — validado pelo
  usuario (leitura normal apos o reparo). **Corrigir no esquema/PCB da proxima revisao.** Sondas mantidas:
  `g_adc_dbg` (half/full/err), `g_boot_rsr`.
- Reinicios observados antes do reparo cessaram apos zerar/`Clean` do buffer DMA (RAM_D1, ECC) em `ADC_Acq_Init`;
  causa provavel, nao provada (sem repro isolada).
- Pendente: ruido em repouso (`last_p2p_counts`) e calibracao de 2 pontos com o manometro em V3.

### 2.2 Valvulas e bomba (2026-09-20) — codigo pronto, AGUARDA bancada
- `Core/Bsp/Valve` (`valve.c` logica pura + `valve_gpio.c` binding): abstracao de polaridade em UM campo
  (`open_level`; hoje NA, pino LOW = aberta). `Valve_Init` leva tudo a ABERTA. Valvula/id invalido reporta OPEN.
- `Core/Bsp/PwmMotor` (`pwm_motor.c` + `pwm_motor_tim.c`): `CCR = potencia*(ARR+1)`; 100 % agora e' 100 % real
  (antes `potencia*ARR` dava 99,99 %). NaN/negativo = 0; `PwmMotor_SetLimit` para teto de bancada.
- `Control_Loop` passou a usar os dois drivers (mesmo comportamento; a malha continua fora do caminho ativo).
  Ainda nao verificado em bancada — como toda mudanca no Control_Loop, exige verificacao com hardware.
- `Core/App/Bench/actuator_bench.c` (logica pura, testada no host): bancada comandada pelo Live Watch
  (`g_act_arm`, `g_act_pump`, `g_act_valves`). Desarmado = bomba 0 + V1..V3 abertas; potencia <= 30 %;
  bomba continua > 5 s = trip; pressao > 15 kPa ou sensor invalido = trip (latch ate desarmar). Habilita com
  `BRINGUP_ENABLE_ACTUATORS=1` (default 0).
- Testes de host: `bash test/host/run.sh` (pressure_core + valve + pwm_motor + actuator_bench).
- Aberto: como a bomba/driver se comporta com o pino em alta impedancia no reset (as valvulas abrem por serem NA;
  confirmar tambem que a bomba fica desligada por pull-down no hardware).

### 2.2 — resultado da bancada de atuadores (2026-09-30)
- **Sensor de pressao**: reparo do VREF+ confirmado pelo usuario — leitura correta.
- **Achado de hardware (aberto)**: no reset/power-up, valvulas e bomba energizam brevemente mesmo com
  pull-down no hardware. Causa provavel: entre o reset e `MX_GPIO_Init()` (primeira coisa em `main()`
  apos os clocks — ja na ordem mais cedo possivel), os pinos ficam em alta impedancia (estado de reset
  do GPIO) por uma janela de alguns ms (startup + HAL_Init + PLL lock), dependendo so' do pull-down
  externo. Se o pull-down nao segura o pino nessa janela, e' revisao de hardware (valor do resistor,
  ou um estagio de enable controlado por RC/poder-bom), nao corrigivel em firmware alem do que ja'
  esta' feito. **Decisao do usuario: adiar teste/mitigacao mais profunda para quando o software de
  controle (Fase 3/4) estiver pronto.**
- **Bomba**: potencia minima estavel medida em bancada ≈ **30%**. Isso e' MAIOR que
  `PUMP_MIN_COMPENSATION_POWER` (0.2) em `control_loop.c` — com esse valor a malha poderia comandar uma
  potencia que nao gira a bomba. **Revisar na Fase 3/4** (ajuste de PID/feedforward com a bomba real).
  Tambem e' igual ao teto da bancada (`ACTBENCH_PUMP_MAX = 0.30`) — sem faixa de sobra para testar
  controle incremental no bench; aceitavel pois o bench foi despriorizado pelo usuario.

### 2.3 Relogio de tempo real — RTC clocado por LSI, nao LSE (2026-10-01) — BUG encontrado, aguarda fix no CubeMX
- **Achado**: apesar do hardware ter cristal LSE + bateria (confirmado pelo usuario na Fase 0), o
  `PeriphCommonClock_Config()` gerado nunca configura `RCC_PERIPHCLK_RTC` — e o `HAL_RTC_MspInit()`
  (`stm32h7xx_hal_msp.c`) usa `RTCClockSelection = RCC_RTCCLKSOURCE_LSI`. O `.ioc` nem habilita o
  oscilador LSE (`RCC_OscInitStruct.OscillatorType` so' tem HSI48/HSI/LSI/HSE).
- **Por que importa**: LSI vive no dominio VDD, nao no dominio de backup (VBAT). Sem alimentacao
  principal, o LSI para e o calendario **congela** mesmo com a bateria presente — a bateria so' mantem
  os registradores, nao o avanco do tempo. Isso anula o proposito de ter bateria+cristal: os
  timestamps de log/ensaio (Fase 5/Apendice C) ficariam errados apos qualquer queda de energia. LSI
  tambem tem baixa precisao (~±5%), inadequado mesmo com VDD presente.
- **Correcao (CubeMX, a fazer pelo usuario)**:
  1. Pinout & Configuration → System Core → **RCC**: em "Low Speed Clock (LSE)", selecionar
     **Crystal/Ceramic Resonator** (mantem LSI ligado — necessario para o IWDG, que usa LSI fixo
     no H7 independente desta escolha).
  2. Aba **Clock Configuration**: no seletor "RTC Clock Mux", trocar de **LSI** para **LSE**.
  3. Gerar o codigo. Conferir no diff: `RCC_OscInitStruct.OscillatorType` deve ganhar
     `RCC_OSCILLATORTYPE_LSE` com `LSEState = RCC_LSE_ON` (ou `_BYPASS` se for oscilador externo, nao
     cristal — confirmar com o usuario qual e' o caso); em `stm32h7xx_hal_msp.c`,
     `RTCClockSelection` deve virar `RCC_RTCCLKSOURCE_LSE`.
  4. **Efeito colateral esperado, unico, no 1o boot apos a troca**: o HAL reseta o dominio de backup
     quando a fonte do RTC muda (`RCC_BDCR_RTCSEL` so' pode mudar via `BDRST`) — isso apaga os
     registradores de backup (calendario, magic de `RTC_CALENDAR_INITIALIZED_BKP_REG`, e o registro
     de fault do `Fault_Manager`). Esperado, nao e' bug; calendario volta ao default e e' reajustado
     normalmente depois.
- **Firmware ja pronto para quando o CubeMX for ajustado** (`Core/Services/Rtc_Service`):
  - `rtc_validity.c` (C puro, testado no host): avalia hora/data lidas do RTC e devolve flags —
    `LSE_NOT_READY`, `BACKUP_DOMAIN_RESET`, `NEVER_SET` (calendario no default exato do
    `MX_RTC_Init()`) e `DATE_IMPLAUSIBLE` (campos invalidos ou ano < 2026).
  - `rtc_service.c` (binding HAL): le `HAL_RTC_GetTime/GetDate` + `RCC_FLAG_LSERDY`, chama
    `RtcValidity_Evaluate`. Chamado uma vez no boot (`RtcService_CheckAtBoot`, logo apos
    `FaultManager_Init`); resultado em `g_rtc_status` (Live Watch).
  - `g_rtc_backup_domain_was_reset` setado dentro do `USER CODE BEGIN RTC_Init 2` (sobrevive a'
    regeneracao) — detecta que o dominio de backup acabou de ser resetado neste boot.
  - Teste de host: `bash test/host/run.sh` (pressure_core + actuators + rtc_validity).

### 2.3 — correção aplicada e verificada pelo usuário (2026-10-01)
- CubeMX ajustado: RCC → Low Speed Clock (LSE) = Crystal/Ceramic Resonator; RTC Clock Mux = LSE.
  `RTCClockSelection` agora `RCC_RTCCLKSOURCE_LSE`, `RTCFreq_Value=32768`. Build Debug/Release limpo.
- CubeMX ligou sozinho o Clock Security System (HSE+LSE) como efeito colateral de usar cristal nos
  dois osciladores — ver `hardware.md` ("RTC / relógio de tempo real") para o comportamento do
  `NMI_Handler` resultante e o item pendente de revisão na Fase 4.
- `I2C1.Timing` recalculado pelo wizard (nao e' causado pela mudanca do RTC) — reverificar EEPROM
  na proxima bancada.
- Fase 2 dada como **concluida**: pressure_sensor, pwm_motor, valve, rtc feitos e testados
  (no que depende de codigo); input (pedal/bt_user/encoder) ja funcional desde a Fase 0/1, falta so'
  a medicao manual de latencia do pedal em bancada (nao bloqueia o avanco de fase).

## Fase 3 — Controle de pressao + simulador (2026-10-01)

- `Core/Services/Control_Core` (C puro, sem HAL): mesma logica de `Control_Loop` (D4), parametrizada
  por `dt_ms` em vez de `HAL_GetTick()`, com protecoes novas (P_MAX_ABS->E001, sensor invalido->E002,
  vazamento em manutencao->E013, timeouts de inflar/desinflar->E003/E004). `Control_Loop.c`
  (hardware) **nao foi alterado** — integracao e verificacao em bancada ficam para a Fase 4.
- `test/host/sim_plant.c`: simulador de planta pneumatica de 1a ordem (nao validado fisicamente),
  so' para exercitar o Control_Core no host.
- `test/host/test_control_core.c`: cenarios de manguito pequeno/grande, vazamento, sensor travado,
  sobrepressao e abort. Todos passam — `bash test/host/run.sh`.
- Relatorio completo (parametros, achados, bugs encontrados nos ganhos de PID nunca testados do
  `Control_Loop.c` atual, decisoes de projeto tomadas no Control_Core): `Docs/dev/sim-report.md`.
- Build Debug/Release do firmware continua limpo (Control_Core entra no include path mas ainda nao
  e' chamado por `main.c` — mesmo padrao de codigo "existe mas nao esta' ligado" que o resto do
  projeto ja usa, ex. o proprio Control_Loop sob APP_MODE_BRINGUP).
- Pendente antes da Fase 4: decidir com o usuario o `overshoot_max` real (hoje so' o exemplo do
  Apendice E, "<= 2 mmHg"); medir T_lag/vazao das valvulas/capacitancia do manguito na bancada e
  re-tunar o mesmo simulador antes de tocar no hardware de verdade.

## Fase 4 — Controle no hardware (inicio, 2026-10-01)

- **Decisao do usuario**: manter `overshoot_max` ja citado (Apendice E, <= 2 mmHg); ajustes finos de
  PID/bandas ficam para quando o ciclo completo ja estiver rodando no hardware, nao antes.
- `Core/Services/Control_Loop` agora delega o ensaio automatico (IDLE/INFLATING/STABILIZING/
  STABILIZED/DEFLATING_FAST/FAULT) ao `Control_Core` (Fase 3). CONFIG (modo manual da tela de
  config) e LEAK_TEST (calibracao) continuam com a logica antiga, intocados.
- `EEPROM_Storage_LoadDefaults()` atualizado com os ganhos de PID e a banda de estabilizacao
  validados SO' no simulador (`kp=0.8 ki=0.015 kd=0.15 i_min=-8 i_max=8`, `stabilization.band_mmhg=3.0`)
  — os valores antigos (nunca testados) causavam ~60 mmHg de overshoot. Ainda pendente de ajuste na
  bancada de verdade.
- Jitter do loop de controle instrumentado via DWT (`ControlLoop_GetMaxJitterCycles()`), exposto no
  bring-up como `g_control_jitter_us`. Erro do ensaio automatico em `ControlLoop_GetLastError()`
  (`g_control_last_error` no bring-up).
- **Bring-up novo: `BRINGUP_ENABLE_CONTROL`** (default **0**, nunca testado em hardware ainda).
  Mutuamente exclusivo com `BRINGUP_ENABLE_ACTUATORS` (os dois comandam os mesmos atuadores) —
  por isso `BRINGUP_ENABLE_ACTUATORS` voltou a 0 neste commit. Liga o ensaio automatico de verdade
  pela primeira vez no hardware: pedal/botao do encoder insufla/desinfla, setpoint inicial forcado a
  **40 mmHg** (bem abaixo do default de 120 mmHg) para o primeiro teste. Variaveis de diagnostico:
  `g_control_runtime` (state/pressure_display/setpoint), `g_control_last_error`, `g_control_jitter_us`.
- **Checklist de bancada (Parte C/Fase 4 do prompt, antes de habilitar)**:
  1. Manguito/reservatorio de **volume conhecido**, NUNCA direto num paciente ou membro nesta fase.
  2. Confirmar visualmente que as 3 valvulas e a bomba respondem (reusar o teste da Fase 2 se preciso).
  3. Habilitar `BRINGUP_ENABLE_CONTROL=1`, gravar, acompanhar `g_control_runtime->state` no Live Watch.
  4. Testar 1 ciclo completo em 40 mmHg: inflar -> estabilizar -> pedal -> desinflar -> IDLE.
  5. So' depois subir `g_bringup_sys_cfg.current_setpoint_mmhg` aos poucos (Live Watch), repetindo o
     ciclo a cada degrau.
  6. Registrar overshoot, tempo ao setpoint e `g_control_jitter_us` em cada degrau — isso vira o
     proximo ajuste do simulador e, depois, da EEPROM.
- Build Debug/Release limpo com a flag em 0 (default) e em 1 (testado so' por compilacao).

## Incidente: boot travado em SystemClock_Config, bomba ligada sem parar (2026-10-11)

- **O que aconteceu**: apos a correcao do RTC (LSE, Fase 2.3), um power-on frio real (nao so' reset
  de debugger) comecou a falhar em `HAL_RCC_OscConfig()` (LSE nao fica pronto dentro do timeout de
  5000 ms configurado) — comecou intermitente, depois passou a falhar sempre. Como isso acontece
  ANTES de `MX_GPIO_Init()` rodar, o pino da bomba (PC6) nunca e' configurado e fica no estado de
  reset (alta impedancia) — igual ao achado de reset da Fase 2, so' que permanente, porque
  `Error_Handler()` trava para sempre em `while(1)` sem IWDG ativo ainda (so' inicia depois, em
  `MX_IWDG1_Init()`). **Bomba ficou ligada continuamente, sem controle.** Usuario cortou a
  alimentacao fisicamente.
- **Corrigido (defesa em profundidade, generica)**: `Error_Handler()` agora forca bomba off e
  V1/V2/V3 abertas (GPIO direto, sem depender de nenhum init anterior ja ter rodado) ANTES de travar
  — cobre qualquer chamador futuro de `Error_Handler()`, nao so' este caso. Dentro de `USER CODE
  BEGIN/END Error_Handler_Debug`, sobrevive a regeneracao do CubeMX.
- **Causa raiz (hardware, pendente)**: capacidade de drive do LSE ficou em `RCC_LSEDRIVE_LOW`
  (minimo) quando o CubeMX gerou a config do RTC. Instrucao dada ao usuario: RCC -> LSE Drive
  Capability -> Medium Low (ou mais, se persistir). O padrao intermitente->constante tambem pode
  indicar problema fisico no cristal/capacitores de carga — avaliar se o drive mais forte nao
  resolver.
- **Risco estrutural ainda aberto**: `SystemClock_Config()` gerado pelo CubeMX configura HSE+HSI+
  HSI48+LSI+LSE numa unica chamada a `HAL_RCC_OscConfig()` — uma falha do LSE (RTC) bloqueia TODO o
  boot, inclusive HSE/PLL, GPIO e watchdog, que nao tem nenhuma relacao funcional com o RTC.
  Desacoplar isso exigiria editar `SystemClock_Config()` fora de marcador USER CODE (sera' sobrescrito
  na proxima regeneracao do CubeMX, que nao oferece opcao de separar os osciladores) — avaliar com o
  usuario se vale a pena antes da Fase 4 continuar, dado o que acabou de acontecer.

## HUD de bancada no display (2026-10-11) — alternativa ao Live Watch

- **Achado**: a extensao STM32 do VS Code em uso (`stm32-vscode-extension 3.11.0`,
  `stm32cube-ide-debug-core 1.5.0`) tem Live Watch **somente leitura** — inspecionei o `.js`
  compilado e o `.d.ts`: so' existe `addWatchExpr`/`removeWatchExpr`/`getCopyValue`, nenhum
  `setValue`/`setVariable`. Nao e' configuracao de `launch.json`; a feature de editar
  valor em execucao nao existe nesta versao (diferente do CubeIDE classico/Eclipse).
  `-exec set var` pelo Debug Console tambem nao funcionou para o usuario (causa nao
  diagnosticada — pode ser a mesma limitacao do adapter).
- **Solucao**: HUD no proprio display (bring-up LVGL, `BRINGUP_ENABLE_CONTROL=1`), sem
  depender do debugger. O arco ja usado no bring-up vira o knob do setpoint (0 a
  `ARC_SETPOINT_MAX_MMHG`=150 mmHg, girar o encoder ajusta direto); labels mostram
  estado (`s_state_names`), pressao atual/setpoint e ultimo erro (`E0xx`). Atualizado
  so' pela uiTask (unico lugar que toca LVGL). Escrita em
  `g_bringup_sys_cfg.current_setpoint_mmhg` sem lock (corrida benigna de 1 float entre
  tarefas, nao e' dado de seguranca).
- Formatacao de ponto flutuante feita a mao (`format_1dp`, so' `%d`/`%s`) porque o
  projeto linka `--specs=nano.specs` sem `-u _printf_float` — `%f` em `snprintf`
  silenciosamente nao funcionaria.

## LSE — BUG aberto (2026-10): falhou de novo mesmo com Medium High

- **Historico**: Low (1a falha, intermitente->constante) -> Medium High (testado, **tambem falhou**) ->
  usuario voltou RTC para LSI por enquanto para destravar o boot e continuar os testes de controle.
- **Estado atual**: `RTCClockSelection = RCC_RTCCLKSOURCE_LSI`, sem LSE, sem CSS. RTC funciona mas
  sem persistencia de hora entre quedas de energia (mesma limitacao pre-Fase 2.3).
- **Hipotese**: ja' tentamos 2 niveis de drive strength sem sucesso — comeca a parecer problema de
  hardware (cristal de 32,768 kHz ou capacitores de carga), nao so' ajuste de firmware. Proximo
  passo (fora do escopo de firmware): inspecionar fisicamente a solda do cristal e os capacitores de
  carga; medir a oscilacao com osciloscopio/analisador se possivel antes de tentar High (o nivel
  mais forte restante no CubeMX).
- **Marcado no codigo**: comentario BUG em `Core/Src/main.c`, `USER CODE BEGIN 2`, logo antes de
  `RtcService_CheckAtBoot()` (sobrevive a regeneracao do CubeMX).

## Bug corrigido: FAULT/E002 falso-positivo no boot travava o ensaio (2026-10)

- **Sintoma**: tela liga direto em FAULT/E002; INFLATING nunca liga a bomba.
- **Causa**: `sensor_fault_debounce_ms` estava em 50 ms — menor que o transiente normal de
  inicializacao do ADC (`ADC_Acq_Init` zera o buffer do DMA antes de armar; os primeiros blocos
  processados por `ADC_Acq_Update()` podem misturar amostras zeradas com reais ate' o buffer
  circular ser todo renovado), disparando `OUT_OF_RANGE` falso por tempo suficiente para latchar
  E002 — e como `SYSTEM_STATE_FAULT` so' sai por intervencao explicita (ainda nao implementada), a
  bomba nunca tinha chance de ligar depois disso, mesmo pedindo INFLATING.
- **Corrigido**: `sensor_fault_debounce_ms` subiu para 300 ms (`Core/Services/Control_Loop/Src/control_loop.c`).
  Nao e' um valor medido/validado — placeholder generoso o suficiente para nao mascarar uma falha
  real de sensor durante um ensaio (que normalmente dura segundos, nao algumas centenas de ms).

## Bugs corrigidos: bomba nunca ligava + encoder nao mudava o setpoint (2026-10)

1. **HUD escrevia no campo errado**: `uiTask` escrevia em `g_bringup_sys_cfg.current_setpoint_mmhg`,
   mas o `Control_Core` so' le `g_control_runtime->setpoint_mmhg` (copiado de `current_setpoint_mmhg`
   UMA VEZ, em `ControlLoop_Init`, nunca mais depois) — girar o encoder nao tinha efeito nenhum no
   ensaio. Corrigido chamando `ControlLoop_SetSetpointMmHg()` (API publica certa, atualiza os dois
   campos com o clamping devido).
2. **Bomba nunca saia da inercia**: com os ganhos simulados (Fase 3), a saida do PID em 40 mmHg ficava
   em ~1-4% de duty — bem abaixo dos ~30% que a bancada de atuadores (Fase 2) ja tinha medido como
   minimo pra bomba real girar. O simulador nunca modelou esse limiar fisico (inercia/atrito estatico
   do motor), entao o ganho "funcionava" so' no simulador. Corrigido: novo piso
   `CONTROL_CORE_PUMP_MIN_EFFECTIVE = 0.30` em `control_core.c`, aplicado so' enquanto o erro ainda
   esta' alem da banda de estabilizacao (nunca perto do alvo — diferente do piso removido na Fase 3,
   que causava ~60 mmHg de overshoot por agir ate' 5 mmHg do alvo).
   - **Efeito colateral, esperado**: overshoot do manguito pequeno/rapido no simulador piorou de
     ~3 para ~11 mmHg — o mesmo piso que da' a bomba autoridade suficiente pra girar tambem da' mais
     "punch" ao controlador, e a banda de alivio atual (0.5 mmHg) nao segura essa punch a tempo num
     manguito rapido. Documentado em `Docs/dev/sim-report.md`; retunar com T_lag/vazao REAIS medidos
     na bancada, nao mais so' no simulador — o numero exato do piso (0.30) tambem precisa confirmacao
     (foi so' o que a bancada mostrou, nao um minimo medido com precisao).

## Bomba de embolo: E003 falso, V3 nao abria ao desinflar (2026-10)

- **Dado novo de bancada**: a bomba e' de embolo (curso discreto), nao fluxo continuo — a pressao
  real sobe em degraus a cada curso, nao suavemente. Isso faz o erro cruzar a banda de
  estabilizacao repetidamente, alternando INFLATING<->STABILIZING; `inflate_elapsed_ms` soma nos
  dois estados e passava de `t_inflar_max_ms` (60 s) antes do ensaio progredir o suficiente.
  **Corrigido**: `t_inflar_max_ms` subiu para **180000 ms** (placeholder generoso, nao e' tuning
  fino — a ondulacao da bomba de embolo ainda nao foi tratada de verdade, so' deixa de abortar um
  ensaio que esta' progredindo).
- **V3 passou a abrir tambem em DEFLATING_FAST** (pedido do usuario na bancada) — o prompt do
  projeto ja' previa isso ("V3 e' usada para desinflar o manguito e para calibracao", secao 2.3);
  a implementacao da Fase 3/4 tinha deixado so' V1+V2, oversight meu. Corrigido em
  `handle_deflating()` e em todos os pontos que aplicam o estado de desinflar imediatamente
  (abort em INFLATING/STABILIZING, timeout E003).
- **Pendente (nao e' bug, e' tuning)**: subida ainda lenta e com ondulacao por causa do embolo.
  Converter o piso de 30% numa estrategia melhor para bomba de embolo (ex.: banda/histerese
  maiores para tolerar os degraus, ou um filtro na leitura antes de comparar com a banda) fica
  para quando o resto do ensaio estiver fechado ponta a ponta.

## Decisões P1/P2 (2026-10, confirmadas pelo usuário)

- **P1 — NC0x e E0xx ficam SEPARADOS**: NC0x = conformidade clínica do ciclo (ex.: ficou dentro da
  tolerância?). E0xx = falha técnica do equipamento (Apêndice D). Um ciclo pode ser tecnicamente
  limpo (sem E0xx) e ainda assim `Não conforme` (NC01-NC08), e vice-versa — um erro técnico durante
  o ciclo se reflete em NC08 ("falha técnica do dispositivo") além do próprio código E0xx no log de
  erros. Confirma a proposta já registrada em `formato-logs.md` §C1.
- **P2 — Participante ≠ operador**: participante (`P001`, `P002`...) é o paciente/sujeito do
  ensaio; operador é o profissional que opera o equipamento (cadastro das telas de config). Os dois
  campos coexistem no registro do ciclo. Confirma `formato-logs.md` §C3.

## Fase 5.1 — Audit_Trail: SHA-256, encadeamento de hash, NC00-NC08 (2026-10-11)

- `Core/Services/Audit_Trail` (C puro, sem HAL/FatFS, testado no host):
  - `sha256.c`: implementacao de referencia (FIPS 180-4), testada contra os vetores oficiais do
    NIST (vazio, "abc", 56 bytes cruzando a borda do padding) — os 3 valores foram conferidos de
    forma independente com `sha256sum`/`openssl dgst` antes de entrar no teste, nao so' de
    memoria. O H723 tem HASH por hardware com SHA-256 (`HAL_HASHEx_SHA256_*`); migrar e' uma
    otimizacao futura, nao bloqueia o uso desta versao (a trilha grava 1 linha por vez, nao e'
    caminho critico de tempo).
  - `audit_chain.c`: `hash = SHA256(prev_hash_hex || conteudo_da_linha)`, igual ao Apendice C/
    `formato-logs.md` regra 2. `AuditChain_VerifyLine()` para auditar um arquivo existente
    (criterio de aceitacao da Fase 5: corte de energia nao pode corromper registros anteriores).
  - `cycle_record.c`: avalia NC00-NC08 a partir das metricas do ciclo, usando os limites
    preliminares de `formato-logs.md` §1. Testado contra os DOIS exemplos do documento-fonte
    (ID000123 conforme, ID000126 NC05) — ground truth real, nao inventado.
- **Decisoes de interpretacao feitas SEM confirmacao explicita do usuario** (documentadas em
  `cycle_record.h`, revisar antes de usar em ensaio real):
  1. Limites "ate' Xs"/"1 a 2s" tratados como teto apenas (mais rapido nunca e' nao-conformidade)
     — inferido do proprio exemplo ID000123 (descompressao 0,94s, abaixo de "1s", e' Conforme).
  2. Overshoot (pico > 105% do alvo) dobra como NC02, por nao existir codigo dedicado na tabela.
  3. NC01 (alvo nao atingido) = media do plato fora da banda; NC02 (instabilidade) = minimo/
     maximo/pico fora da banda mesmo com a media ok.
  4. Prioridade quando mais de um NC falha: NC08 > NC07 > NC01 > NC02 > NC03 > NC04 > NC05 > NC06.
- **Decisoes P1/P2 confirmadas pelo usuario** (ver secao acima): NC0x e E0xx ficam separados;
  participante != operador.
- Pendente (Fase 5.2): `storage_task` de verdade (fila + FatFS/SDMMC), layout de arquivos do
  Apendice C, politica de cartao ausente/cheio (E005), rotacao mensal dos logs. Nada disso foi
  tocado ainda — hoje so' existe a logica pura de hash/NC, sem gravar em lugar nenhum.

## Fase 5.2 (inicio) — get_fattime(), estatisticas de ciclo, achado de LFN (2026-10-11)

- **`get_fattime()` corrigido** (`FATFS/App/fatfs.c`, dentro de USER CODE — sobrevive a regeneracao):
  antes retornava 0 sempre (todo arquivo gravado ficava com timestamp 1980-01-01); agora le o RTC
  de verdade. Dependia do RTC já estar inicializado antes do 1o `f_open()`, o que ja' e' o caso
  (`MX_RTC_Init()` roda antes de qualquer tarefa).
- **`Control_Core` ganhou estatisticas de ciclo** (`ControlCore_CycleStats_t`, Fase 5): pico, media/
  min/max do plato, tempo de insuflar/plato/desinflar, pressao residual, se foi abortado pelo
  operador, se teve falha tecnica. Alimenta diretamente `CycleRecord_Evaluate()` (Fase 5.1) —
  antes nao existia NENHUM dado real de ciclo para avaliar NC00-NC08, so' a logica de avaliacao.
  **Bug encontrado e corrigido durante o teste de host**: a finalizacao (`finalized=1`, no instante
  exato de voltar a IDLE) estava dentro de um `if (rt->state != IDLE)` — ou seja, o proprio tick em
  que o estado vira IDLE era pulado, e a estatistica nunca finalizava. So' apareceu ao escrever um
  teste que rodava o ciclo completo ate' IDLE (os testes anteriores paravam antes disso).
- **Achado — nomes de arquivo do Apendice C nao cabem no FatFS atual**: `_USE_LFN=0` em
  `FATFS/Target/ffconf.h` (nomes curtos, 8.3) mas o padrao `T00000123.rec` tem 9 caracteres na
  parte do nome (T + 8 digitos), 1 a mais que o limite de 8.3. **Pendente: habilitar LFN no
  CubeMX** (Middleware → FATFS → "Long Filename Support") antes de gravar esses nomes de verdade
  no cartao — nao afeta a logica pura (so' formata strings), mas vai falhar/truncar quando o
  `storage_task` real tentar `f_open()` com esse nome.
- Pendente (resto da Fase 5.2): formatacao dos arquivos `.rec`/`.csv`/`index.csv`/logs (Apendice C),
  `storage_task` com fila, SDMMC real (bancada do usuario), politica de cartao ausente/cheio (E005).

## LFN habilitado no FatFS (2026-10-11) — resolve o achado da Fase 5.2

- Usuario aplicou no CubeMX: FATFS -> Set Defines -> USE_LFN = "Enabled with dynamic working
  buffer on the STACK" (valor 2). Diff conferido: so' `_USE_LFN 0 -> 2` em `ffconf.h` e o novo
  `ccsbcs.c` (tabela de code page, exigido pelo LFN com `LFN_UNICODE=0`/`CODE_PAGE=850`) adicionado
  ao `cmake/stm32cubemx/CMakeLists.txt`. Nada de supply/clock/outros modulos mudou. Build Debug/
  Release limpo. Nomes `T00000123.rec` (Apendice C) agora cabem.

## Fase 5.3 — formatacao dos arquivos do SD (2026-10-11)

- `Core/Services/Audit_Trail/storage_format.c` (C puro, testado no host): monta os caminhos e o
  conteudo de `.rec`, `.csv` (so' o caminho — a curva de pressao amostrada em si fica para quando o
  `storage_task` existir), `index.csv` e os 3 logs (`events`/`errors`/`audit`), seguindo o Apendice C
  + `formato-logs.md`.
- Decisoes de unificacao (documentadas em `storage_format.h`, revisar antes de ensaio real):
  contador de 8 digitos (`T00000123`) adotado em todo lugar, nao so' no nome do arquivo; numeros com
  PONTO decimal (nao virgula do exemplo PT-BR do documento-fonte); `index.csv` segue o Apendice C
  literal (`;`-separado, com hash) — a "Exportação CSV" de `formato-logs.md` §5 e' um artefato
  diferente (provavel Fase 7, ferramenta de PC), nao o que o firmware grava a cada ensaio.
- Testado contra os 2 exemplos reais do documento-fonte (NC00 e NC05 — mesmos usados no
  `cycle_record`) e contra o exemplo de linha de log do Apendice C (campos e encadeamento de hash).
- Build Debug/Release limpo, cppcheck sem achados.
- Pendente: `storage_task` de verdade (fila + FatFS), geracao do `.csv` da curva de pressao
  amostrada, politica de cartao ausente/cheio (E005), rotacao mensal — precisa da bancada do
  usuario com cartao SD.

## Fase 5.4 — storage_task real (fila + FatFS), nunca testada em hardware (2026-10-11)

- `Core/Services/Audit_Trail/storage_task.c`: fila estatica (`osMessageQueueNew` com `StaticQueue_t`,
  profundidade 8 — DTCM ja' esta' ~85% usada, mantida modesta), API `StorageTask_Log{Event,Error,
  Audit}()`/`SubmitTestRecord()` (copiam os dados para a mensagem, seguro usar buffer de pilha do
  chamador), `StorageTask_Run()` (corpo da tarefa: monta o SD com `f_mount(..., 1)`, tenta de novo a
  cada 2 s se falhar — E005, nunca trava; processa a fila com `osMessageQueueGet` com timeout de
  200 ms, cria diretorios faltantes com `f_mkdir` nivel a nivel, grava em modo append).
- Confirmado (nao e' pendencia): `_FS_REENTRANT=1` ja' tem os callbacks de sincronizacao
  implementados (`syscall.c`, mutex/semaforo CMSIS-RTOS2 criado dentro do `f_mount()`).
- **`BRINGUP_ENABLE_STORAGE`** (default 0, NUNCA testado em hardware): liga `StorageTask_Run()` de
  verdade na `storageTask` e faz a `appTask` enfileirar 1 evento de teste a cada ~3 s (mensagem
  numerada, timestamp do RTC) so' para exercitar fila -> gravacao -> hash encadeado, sem depender do
  ensaio completo. Diagnostico: `g_storage_stats` (Live Watch) — `sd_mounted`,
  `messages_processed`, `write_errors`, `remount_attempts`, etc.
- **Custo de RAM**: com a flag ligada, DTCM sobe de 84,7% para 86,8% (+2,7 KB, a fila estatica) —
  a folga ja' era pequena (achado antigo da Fase 1); acompanhar se mais filas/buffers forem somados.
- **Checklist de bancada**:
  1. Cartao SD formatado em FAT32, inserido.
  2. Ligar `BRINGUP_ENABLE_STORAGE=1`, gravar.
  3. Acompanhar `g_storage_stats.sd_mounted` (deve virar 1) e `messages_processed` subindo a cada
     ~3 s.
  4. Retirar o cartao, confirmar que o sistema NAO trava — `sd_mounted` deve voltar a 0,
     `remount_attempts` subir, sem reset nem hang.
  5. Reinserir o cartao, confirmar que `sd_mounted` volta a 1 sozinho (remount automatico) e a
     gravacao continua.
  6. Tirar o cartao do equipamento, ler no PC: `/logs/events/AAAA-MM.log` deve ter as linhas
     numeradas, cada uma com `prev=`/`hash=` corretos (conferir manualmente ou com um script que
     recalcula SHA-256 — ainda nao temos essa ferramenta de PC, Fase 7).
- Pendente (fora do escopo desta versao): carregar o ultimo hash do mes anterior ao trocar de mes
  (hoje sempre reinicia do genesis); buffer de ENSAIO em RAM + gerador do `.csv` da curva de pressao
  amostrada; `f_sync` periodico (so' sincroniza no `f_close` de cada linha); wiring de
  `StorageTask_Log*()` em pontos reais do sistema (Fault_Manager, Control_Loop via appTask, EEPROM —
  nenhum deles enfileira nada ainda, so' o teste de bancada acima).

## Fase 5.4 (bancada) — 1a vez com SDMMC real: 3 bugs de DMA/memoria encadeados (2026-10-11/12)

Primeira sessao de bancada do `storage_task`. O cartao nao montava, depois montava mas nao
escrevia, depois escrevia "com sucesso" mas o arquivo ficava vazio — tres sintomas, tres causas
raiz DIFERENTES, todas da mesma familia (buffer usado como alvo de DMA em memoria que a DMA/IDMA
nao alcanca). Fixes aplicados nesta ordem:

1. **`f_mount()` falhava com `FR_DISK_ERR`**: `FATFS/App/fatfs.c` (gerado, SEM marcador `USER CODE`
   nas linhas `FATFS SDFatFS;`/`FIL SDFile;`) declara esses globais como `.bss` simples ⇒
   `DTCMRAM` por padrao no linker script. A IDMA interna do SDMMC1 e' um mestre de barramento na
   matriz AXI, igual DMA1/DMA2 — NAO alcanca DTCM (mesmo motivo do `.dma_buffer` ja' existente para
   LVGL/ADC). `fs->win` (buffer de setor do FatFS, dentro de `SDFatFS`) e' o alvo da 1a leitura do
   boot sector em `f_mount()`. **Fix**: nova secao `.fatfs_dma_buffer` em `STM32H723xG_flash.ld`,
   ANTES de `.bss` no script, capturando `*(.bss.SDFatFS)`/`*(.bss.SDFile)` (nomes de secao
   individuais por causa de `-fdata-sections`, ja' ligado no projeto) e mapeando para `RAM_D1` — sem
   tocar nos arquivos gerados. **Efeito colateral**: CMake nao religava sozinho quando so' o `.ld`
   mudava (`LINK_DEPENDS` nao estava setado) — adicionado em `CMakeLists.txt` (arquivo raiz, nunca
   regenerado pelo CubeMX, comentario explica o "generated only once" no topo do arquivo).
2. **Passou a montar (`FR_OK`) mas ficava `FR_NO_FILESYSTEM`**: D-Cache do Cortex-M7 habilitado
   (`SCB_EnableDCache()`) + `RAM_D1` cacheavel + `sd_diskio.c` com manutencao de cache DESLIGADA
   (`ENABLE_SD_DMA_CACHE_MAINTENANCE` comentado no template) — o core lia copia obsoleta de
   `fs->win` logo apos a IDMA escrever dados frescos la'. **Fix inicial**: habilitar essa define
   (USER CODE, sobrevive a regeneracao). **Depois revertido** (ver item 6) — o usuario ja' tinha
   passado por um caso parecido em outro projeto e resolveu so' desabilitando D-Cache de vez
   (`SCB_EnableDCache()` comentado em `main.c`); reabilitar D-Cache foi testado de novo nesta sessao
   e NAO funcionou — D-Cache fica desabilitado neste projeto por ora, causa raiz exata nao
   totalmente explicada (possivelmente MPU_Config()/regiao de RAM_D1 sem atributo cacheavel
   configurado corretamente para coerencia total). **Pendente**: investigar reabilitar D-Cache
   corretamente (MPU + cache maintenance) quando performance de renderizacao exigir.
3. **`SD_TIMEOUT` (sd_diskio.c) 30s de busy-wait sem `osDelay`**: com `storageTask` acima de
   `uiTask` em prioridade (por design), um cartao removido no meio de uma escrita travava a IHM por
   ate' 30s (o escalonador nunca da' CPU pra' tarefa de prioridade mais baixa enquanto a de cima
   gira em busy-wait). **Fix**: `SD_TIMEOUT` redefinido para 1s (USER CODE, `beforeFunctionSection`,
   depois da definicao original — `#undef`+`#define`, unica forma de sobrepor um `#define` sem
   marcador proprio ao redor dele).
4. **Falso-positivo investigado e descartado — `ClockDiv` do SDMMC1**: ao tentar isolar o problema
   acima do SD_TIMEOUT, cheguei a reverter `SDMMC1.ClockDiv` de volta a 5 (20MHz) achando que
   `ClockDiv=0` (bypass) estava aplicando 200MHz direto no barramento do cartao — **errado**: o
   usuario ja' tinha configurado `RCC.SDMMCFreq_Value=20000000` direto no Clock Configuration, entao
   `ClockDiv=0` (bypass) ja' dava exatamente 20MHz, config deliberada e correta. Revertido de volta.
   Licao: conferir o `RCC.SDMMCFreq_Value` no `.ioc` antes de mexer no `ClockDiv` isoladamente.
5. **Falso-positivo investigado e descartado — `_FS_LOCK`**: `f_open()` retornando `FR_INT_ERR`
   (tabela de locks do FatFS, `ffconf.h` `_FS_LOCK=2`) parecia apontar para a tabela esgotada;
   aumentar para 4 nao resolveu sozinho (a causa real era o item 6) — reusuario reverteu para 2 via
   CubeMX e ficou assim, sem necessidade do aumento.
6. **"Sucesso" falso + `FR_LOCKED` alternado — a causa raiz real**: duas descobertas que se
   encadeiam:
   - `append_line()` (`storage_task.c`) descartava o retorno de `f_close()` (`(void)f_close(...)`)
     — `f_close()` faz `f_sync()` (grava a entrada de diretorio/tamanho do arquivo) ANTES de
     liberar o lock do arquivo (`ff.c`: `dec_lock()` so' roda se `f_sync()==FR_OK`); uma falha de
     sync silenciosa contava como sucesso (`messages_processed++`) e deixava o lock PRESO, travando
     a proxima abertura do MESMO arquivo com `FR_LOCKED`. Corrigido: retorno de `f_close()` agora
     conferido, erro real (`last_write_step=5`).
   - Com o retorno conferido, ficou claro que `f_sync()` sempre falhava com `FR_DISK_ERR` — causa:
     `_FS_TINY=0` (`ffconf.h`) da' a cada `FIL` aberto um buffer de setor PROPRIO (`fp->buf[512]`),
     usado por `f_write()` para escritas parciais e mandado ao cartao via DMA dentro de
     `f_sync()`/`f_close()` (`disk_write(fs->drv, fp->buf, ...)`, `ff.c`). `append_line()` declarava
     `FIL file;` como variavel LOCAL (pilha da `storageTask` = DTCM) — mesmo problema do item 1,
     agora no objeto `FIL`. `f_write()` "funcionava" sempre (so' copia pro buffer, sem DMA); so' no
     `f_sync()` (1o DMA de verdade deste `FIL`) e' que falhava. **Fix**: `FIL` movido para
     `static ... DMA_BUFFER` (um unico objeto reaproveitado — `storageTask` so' abre um arquivo por
     vez, serial). Confirmado via `nm` (`0x24003xxx`, RAM_D1). Varredura no resto do projeto: nenhum
     outro `FIL`/`DIR` toca o cartao (driver de FS do LVGL existe mas `LV_USE_FS_FATFS=0`).
7. **HardFault separado em `disp_flush()` (display, nao storage)**: apos os fixes acima, com o
   sistema sob mais carga (SD + render concorrentes), `uiTask` estourou pilha (`r12=0xA5A5A5A5`,
   assinatura ja' conhecida desta sessao) dentro de `SCB_CleanDCache_by_Addr()` chamada em
   `lv_port_disp.c`. **Fix**: `uiTask` 1024 -> 2048 palavras de pilha (CubeMX, FREERTOS -> Tasks).

**Resultado final confirmado em bancada**: cartao monta, `/logs/events/AAAA-MM.log` grava linhas
reais com encadeamento de hash correto (`prev` de cada linha bate com o `hash` da anterior,
primeira linha referencia o genesis de 64 zeros).

**Limpeza pos-validacao**: removido da `appTask` o bloco de teste periodico ("Teste de bancada
#N", a cada 3s) que so' existia para exercitar fila->gravacao->hash sem depender do ensaio
completo — `g_storage_stats` continua atualizado no loop (diagnostico permanente de bancada, nao
e' teste). `BRINGUP_ENABLE_STORAGE` fica `1` (storage validado, mesmo padrao das outras flags de
bring-up ja' confirmadas).

**Pendente, achado nesta sessao mas NAO corrigido (fora de escopo, mexe com timing de
atuador/ADC — precisa validacao de bancada dedicada)**: TIM3 (PWM da bomba) e TIM15 (gatilho do
ADC) ainda estao com os valores da era ~275MHz (TIM3 Period=13749, TIM15 Prescaler=274), nao
retunados para o clock de 400MHz atual (clock timer = 200MHz). Valores corretos para as mesmas
frequencias-alvo (20kHz/1kHz): TIM3 Period=9999 (Prescaler=0 mantido), TIM15 Prescaler=199
(Period=999 mantido). Uma tentativa anterior de aplicar isso via CubeMX nao "pegou" (motivo nao
investigado). Bench-verificar frequencia real com osciloscopio antes/depois de aplicar.

**Decisao permanente deste projeto**: clock do sistema fica em **400MHz** (nao 550MHz, que era o
alvo original) — mais estavel neste hardware especifico ao longo de toda a sessao de depuracao
(HardFaults, SDMMC/PLL2 side-effects ao mirar 550MHz). D-Cache do Cortex-M7 fica **desabilitado**
(`SCB_EnableDCache()` comentado em `main.c`) — reabilitar causa HardFault em `disp_flush()`, ja'
tentado duas vezes nesta sessao.

## Fase 6 — Reescrita completa da IHM (2026-10-12, build limpo, NUNCA testada em hardware)

`Core/App/HMI_UI/*` existia desde Fase 3/4 mas nunca rodava de verdade (`HMI_Init()`/`HMI_Update()`
presos no `#else` morto de `APP_MODE_BRINGUP`) — o que rodava no lugar era um HUD cru (arco+3
labels) direto em `main.c`. A "tela de configuracao" tambem era na real um painel de ENGENHARIA
(ganhos PID crus, calibracao do sensor, PWM manual, valvulas, teste de vazamento), nao a tela
clinica de operador do prompt do projeto. Reescrita completa, plano salvo em
`.claude/plans/smooth-wishing-wirth.md` (fora do repo, so' nesta maquina).

- **Telas novas** (`Core/App/HMI_UI/{Inc,Src}`): `ui_theme` (paleta/estilo unico, antes repetido em
  cada arquivo), `ui_session` (operador/participante/ciclo — IDs numericos simples, "OP03"/"P037";
  cadastro com nome fica para quando houver teclado virtual), `ui_boot_screen` (logo estatico +
  status real de SD/RTC, SEM a animacao via streaming do Apendice C — fora de escopo), `ui_home_screen`
  (tela principal: pressao/estado/setpoint/tempo-decorrido-e-pico/operador-participante/data-hora/
  status do SD), `ui_menu_screen` (hub: Novo Ensaio/Ajustes/Voltar), `ui_new_test_screen` (operador/
  participante/setpoint, "Iniciar" ja' chama `ControlLoop_StartInflation()`), `ui_result_popup`
  (NC00-NC08 + pico/tempo/overshoot, **primeira vez que a IHM grava um ensaio REAL no SD** via
  `StorageTask_SubmitTestRecord()` — antes so' existia o teste de bancada periodico, removido),
  `ui_error_popup` (E001-E004/E013 em pt-BR, tabela do Apendice D, fallback generico para codigos
  ainda nao implementados). `ui_config_screen.c/h` (painel de engenharia) virou `ui_settings_screen`,
  mesmo conteudo + data/hora (`HAL_RTC_SetTime/SetDate`, novo) + operador ativo + info (FW/device
  id/status do SD). `ui_main_screen.c/h` removido (virou boot_screen + home_screen).
- **Achado de arquitetura importante**: o "1 clique em IDLE inicia o ensaio" (prompt, secao 2.2) JA'
  estava implementado corretamente em `inputTask` (`main.c`, `StartInputTask`, roda a 1ms) — NAO era
  um atalho de bancada descartavel como a 1a leitura sugeria; e' a implementacao certa do requisito
  de latencia <=2ms (a UI roda a 20ms, lenta demais). A IHM so' observa a transicao de estado
  resultante para avancar `UiSession_t.cycle_number` (`ui_home_screen.c`, `ui_track_cycle()`) —
  funciona tanto pelo clique fisico quanto pelo botao "Iniciar" da tela de novo ensaio, sem contar
  duas vezes.
- **Novo em `Control_Loop`**: `ControlLoop_GetCycleStats()` (so' repassa
  `ControlCore_GetCycleStats(&s_control.cc)` — nenhuma mudanca de comportamento de PID/maquina de
  estados, so' expoe o que ja' existia para quem nao tem acesso ao `ControlCore_t` interno).
- **`fw_version.h`** (`Core/Common/Inc`, novo): `FIRMWARE_VERSION`/`DEVICE_ID` — 1a fonte real
  desses dados (antes so' preenchidos por teste de host com valor fixo); `StorageFormat_RecInfo_t.
  last_calibration` continua zerado (workflow de calibracao ainda nao existe).
- **`main.c`**: HUD cru removido (`s_ctrl_arc`/`s_ctrl_label_*`/`s_state_names`/`format_1dp`/
  `ARC_SETPOINT_MAX_MMHG`), substituido por `HMI_Init()`/`HMI_Update()` atras do mesmo
  `BRINGUP_ENABLE_CONTROL` que ja' guardava `ControlLoop_Init()` (a IHM chama
  `ControlLoop_StartInflation()`/`GetCycleStats()`/`GetLastError()`, precisa de Control_Loop
  inicializado). Com `BRINGUP_ENABLE_CONTROL=0` mantem so' um arco de teste minimo (bring-up isolado
  de display/encoder sem controle).
- **Fora de escopo nesta entrega** (ver plano): streaming da animacao de boot do SD (Apendice B —
  formato `.anim`, `tools/make_bootanim.py`); deteccao nova de E005-E014 (SD/RTC/EEPROM/USB/
  watchdog) em outros modulos — a IHM so' consome o que ja' existe; brilho/volume (backlight e' GPIO
  liga/desliga, sem PWM); apps de PC/USB.
- Build Debug limpo, zero warnings sob `-Wextra -Wconversion -Wshadow -Wundef -Wdouble-promotion
  -Wformat=2 -Werror` (ja' aplicado a `Core/App` via `CMakeLists.txt`). FLASH subiu de ~464KB para
  ~584KB (+120KB, esperado — bastante tela LVGL nova); DTCM 88,2% (+376B, estavel).
- **NUNCA testada em hardware** — pendente checklist de bancada: navegacao completa por
  encoder (girar/clique/clique longo) em todas as telas; clique fisico em IDLE inicia o ensaio;
  popup de resultado some sozinho/por clique e o `.rec`/`index.csv` aparece no cartao com dados
  reais (nao mais so' "Teste de bancada #N"); popup de erro forcando E001-E004; ajuste de data/hora
  persiste apos reset; teste de vazamento da tela de ajustes NAO dispara o popup de resultado
  (supressao deliberada, ver comentario em `hmi_ui.c`).

## Correcao de escopo da IHM + diagnostico de PID (2026-10-14)

Usuario revisou o prompt do projeto e observou que a tela de Ajustes (acima) portava o painel de
ENGENHARIA inteiro (ganhos PID crus, offset/escala do sensor, PWM manual livre, toggle solto de
V1/V2/V3) — o prompt e' explicito que isso nao pertence ao nivel USER da IHM ("Nenhuma variavel de
controle, calibracao ou ajuste de fabrica", secao 2.6); e' exclusivo do app DEV de PC via USB
autenticado (Fase 7/9, nao construida ainda). Decisao do usuario: tirar da IHM agora (nao construir
Fase 7/8/9 de passagem), sintonia fina do PID continua so' por bancada/depurador ate' o app de PC
existir.

- **`ui_settings_screen.c` reescrita de novo**: removido painel de engenharia inteiro (KP/KI/KD/FF/
  Out min/max/I min/max/Ts/Offset/Scale/Banda/Tempo estab./PWM manual/V1,V2,V3 soltas). Mantido so'
  o que o usuario listou como "ajuste necessario pro uso": setpoint (1 spinbox, bound por
  `max_setpoint_mmhg` agora FIXO — nao editavel na IHM), unidade, buzzer (novo: liga/muta + testar),
  calibracao de pressao (novo, ver abaixo), teste de vazamento (mantido — e' diagnostico de uso, nao
  ajuste de engenharia), data/hora, operador ativo, informacoes.
- **Calibracao de pressao (novo)**: reaproveita `PressureCore_CalibrateTwoPoint()`
  (`Pressure_Core/Inc/pressure_core.h`) — ja' existia, pronta e testada no host (`test_pressure_core.c`),
  nunca tinha UI. Fluxo: "Zerar (ar)" chama `ADC_Acq_ZeroNow()` (autocalibracao do zero atmosferico);
  spinbox de "pressao de teste (%)" reaproveita `ControlLoop_SetManualActuators(pct, 1,1,1)` — ABRE
  V3 (manometro de referencia) junto, de proposito, unica excecao ao "sem atuador manual na IHM"
  porque a calibracao precisa disso; "Capturar P1/P2" le `ADC_Acq_GetDiagnostics()->raw_kpa -
  atmospheric_kpa` e o valor que o usuario leu no manometro externo; "Calcular e salvar" roda os 2
  pontos, grava em `s_cfg->sensor_cal` + `EEPROM_Storage_Save()` imediato (nao espera o "Voltar").
- **Buzzer (novo)**: `UiSession_t.buzzer_enabled` (RAM apenas, de proposito — reseta "ligado" a cada
  boot, mais seguro pra' um alarme medico que nao fica mudo pra' sempre por esquecimento). Popups de
  resultado/erro agora TOCAM som de verdade (antes nao tocavam nada) — prompt secao 4 pede tom no
  boot/conclusao/erro; `Buzzer_Beep()` e' sincrono (`osDelay`), bloqueia uiTask ~100-300ms por bipe,
  aceitavel pra' tom curto.
- **Confirmado, sem mudanca de codigo necessaria** (duvidas do usuario que ja' estavam resolvidas):
  calibracao de offset/linearidade do ADC roda no boot (`ADC_Acq_Init()` chama
  `HAL_ADCEx_Calibration_Start(hadc, ADC_CALIB_OFFSET_LINEARITY, ...)`); valvulas V1/V2 ja' ficam
  ABERTAS no power-up (NA por hardware + `Valve_InitGpio()`/`ControlLoop_Init()` confirmam) —
  atmosfera alcanca o sensor pelo caminho principal desde o boot, sem acao extra.
- **Diagnostico de PID (novo, `ControlCore_PidDiag_t` em control_core.h)**: achado do usuario em
  bancada — "a bomba enche muito devagar e quase nunca chega ao setpoint, sempre fica abaixo".
  Confirmado que NAO e' bug: `test/host/run.sh` (`control_core: OK`) mostra que o PROPRIO simulador
  (`sim_plant.c`), com os MESMOS ganhos atuais, alcanca o setpoint normalmente (overshoot 1.8-11.4
  mmHg nos dois casos de teste) — ou seja, o modelo de bomba do simulador nao bate com a bomba real
  (vazao/curva PWM diferente), nao um erro de implementacao do PID. Em vez de adivinhar ganhos novos
  as cegas, `run_pid_iteration()` (control_core.c) agora preenche `cc->pid_diag` a cada passo:
  `error_mmhg`, `p_term_kpa`, `i_term_kpa` (integral ja' com clamp), `d_term_kpa`, `ff_term_kpa`,
  `output_kpa` (soma antes de dividir por `out_max`), `pump_power_pid` (o que o PID pediu, saturado em
  [0,1]) vs `pump_power_final` (o que realmente foi pro PWM, depois do piso de 30%/alivio),
  `floor_applied`/`relief_active`. Exposto via `ControlCore_GetPidDiag()` ->
  `ControlLoop_GetPidDiag()` -> global `g_control_pid_diag` (Live Watch, atualizado a 1ms em
  `StartControlTask`, mesmo padrao de `g_control_last_error`/`g_control_jitter_us`). **Proximo passo
  de bancada**: rodar um ensaio, ler `g_control_pid_diag` durante INFLATING — se `pump_power_pid` e
  `pump_power_final` ficarem baixos com `error_mmhg` grande por muito tempo, o ganho integral
  (`Ki`/`i_max`) provavelmente esta' baixo demais pro pneumatico real (nunca acumula o suficiente pra'
  vencer o que quer que esteja segurando a pressao); se `pump_power_final` ficar sistematicamente MUITO
  menor que `pump_power_pid`, o piso/alivio esta' cortando demais.
- Build Debug limpo do zero (`-Wextra -Wconversion -Wshadow -Wformat=2 -Werror`), testes de host
  passando (`control_core: OK` confirma que os campos novos de diagnostico nao mudaram nenhum
  comportamento). FLASH ~583KB, **DTCM subiu pra' 91,4%** (de 88,2%) — acompanhar; ainda compila/linka
  sem estourar a regiao, mas a margem esta' ficando pequena (~11 KB livres de 128 KB). Nao investigado
  a fundo de onde exatamente vieram os ~4 KB a mais desta rodada (nenhum global novo e' grande o
  bastante sozinho pra' explicar — provavelmente soma de varias mudancas pequenas); se a margem
  continuar caindo, proxima sessao vale medir com `arm-none-eabi-size -A` antes/depois de cada mudanca
  em vez de so' no final.
- **NUNCA testada em hardware.**

### MemManage_Handler ao abrir Ajustes — bug de array, nao falta de memoria (2026-10-14)

1o teste em bancada apos a reescrita acima: `MemManage_Handler` disparava sempre que o usuario
abria a tela de Ajustes (Call Stack: `ui_settings_event_cb -> UI_SettingsScreen_Show ->
HMI_EncoderGroup_Load -> lv_group_add_obj -> lv_group_remove_obj -> lv_obj_get_group`). DTCM
estava em 91,4% na hora, levantando suspeita de esgotamento de heap do LVGL — **descartado**:
`g_lv_mem` (Live Watch) mostrou `used_pct=20%`, `free_biggest_size=49380` (48 KB livres
contiguos), `frag_pct=3%` — heap do LVGL saudavel.

Causa real: `UI_SETTINGS_FOCUSABLE_COUNT` estava `19`, mas `UI_SettingsScreen_Show()` escreve 20
itens em `focusables[i++] = ...` (contagem apos a reescrita da tela cresceu de 19 ->20 e a
constante nao acompanhou). `lv_obj_t * focusables[19]` e' array LOCAL (pilha da uiTask); a 20a
escrita (`s_btn_back`) saiu do array, corrompendo a pilha bem ali — `HMI_EncoderGroup_Load()`
depois leu esse ponteiro corrompido de volta como se fosse um `lv_obj_t*` valido, e
`lv_obj_get_group()` tentou desreferenciar lixo. Fix: `UI_SETTINGS_FOCUSABLE_COUNT = 20`,
comentario novo no define lembrando de conferir a contagem (`grep -c` sugerido) sempre que um
item for adicionado/removido do grupo desta tela. As outras 3 telas (home/menu/new_test)
conferidas e já batiam certo (array declarado == atribuicoes).

### `out_max=1000` — causa raiz real do "nunca alcanca o setpoint" (2026-10-14)

Apos o fix do crash acima, usuario testou de novo e reportou `g_control_pid_diag` em bancada:
`ff_term_kpa` sempre ~20 (constante — esperado, so' depende do setpoint), `pump_power_final`
reportado preso em ~0.3 num teste e em 0.0223 (2,2%) noutro, "o PID so' atua perto do setpoint,
diminuindo ainda mais a potencia". Com os ganhos reais expandidos no Live Watch
(`g_bringup_sys_cfg.pid`: kp=0.8 ki=0.015 kd=0.15 ff=1.5 out_min=0 out_max=1000 i_min=-8 i_max=8)
a conta fechou: todos os termos do PID sao calculados em kPa (`ff_term=ff*setpoint_kpa`,
`p_term=kp*erro_kpa`, `i_min/i_max=+-8` ja' em kPa) — a soma (`output_kpa`) fica tipicamente
entre ~20 e ~45 kPa, mas dividir por `out_max=1000` esmagava isso pra' ~0,02-0,05 sempre — o PID
ficava praticamente inerte; so' o piso de partida (`CONTROL_CORE_PUMP_MIN_EFFECTIVE=0.30`,
control_core.c) dava alguma potencia real, e so' enquanto `error_mmhg > banda`; perto do setpoint
o piso parava de valer e a saida "de verdade" do PID (~2%) assumia — exatamente o comportamento
reportado. Nao era bug de implementacao nem "sintonia fina" — era erro de ESCALA de ~2 ordens de
grandeza num unico parametro, hardcoded em `EEPROM_Storage_LoadDefaults()`
(`eeprom_storage_io.c`) desde sempre como placeholder do simulador, nunca bench-verificado.

- **Fix**: `out_max` 1000.0f -> 40.0f (mesma ordem de grandeza do `output_kpa` tipico). Ainda e'
  so' um ponto de partida calculado, nao bench-verificado — proxima bancada deve observar
  `g_control_pid_diag` de novo com esse valor.
- `EEPROM_STORAGE_LAYOUT_VERSION` 0x0002 -> 0x0003 — achado: o caminho de bring-up ativo chama
  `EEPROM_Storage_LoadDefaults()` incondicionalmente a cada boot (main.c ~linha 542), nunca
  `EEPROM_Storage_Load()`, entao o fix do default ja' vale no proximo boot sozinho; o bump de
  versao e' pro caminho de producao (ainda morto) nao carregar um blob salvo com o valor errado.
- Build limpo, `test/host/run.sh` (`control_core: OK`) sem mudanca — o teste de host usa seus
  proprios parametros fixos, nao `EEPROM_Storage_LoadDefaults()`.

### Fase 7.1 — framing do protocolo USB (COBS+CRC32+frame+dispatch), sem hardware ainda (2026-10-14)

Inicio da Fase 7 (protocolo USB, Apendice A). Levantamento antes de codar: o `.ioc` so' tem o
periferico cru (`MX_USB_OTG_HS_PCD_Init`/`MX_USB_OTG_HS_HCD_Init`, dual-role Device+Host no PHY FS
embutido — ver `Docs/dev/hardware.md` H6/H7, ja' resolvido: implementar so' o papel Device/CDC nas
Fases 7-9); **nenhum middleware `USB_DEVICE`/CDC existe no repositorio** (sem pasta `USB_DEVICE/`,
sem `Middlewares/ST/STM32_USB_Device_Library`, sem `usbd_cdc_if.c`). `StartUsbProtoTask()` em
`main.c` continua stub (`for(;;) osDelay(100);`, sem guarda `#if`).

Decisao de escopo (ver plano salvo nesta sessao): Fase 7 e' grande demais pra uma entrega so' (igual
Fase 5/Fase 6 foram divididas) — este primeiro pedaco (7.1) so' implementa a camada de framing, C
puro, testavel no host, SEM tocar ainda no hardware USB de verdade (isso depende do usuario habilitar
o middleware USB_DEVICE/CDC no CubeMX primeiro — "Passo 0" do plano, ainda pendente).

Novo modulo `Core/Services/UsbProto/{Inc,Src}`, seguindo o precedente de `sha256.c` (C puro, sem
HAL, host-testavel):

- `cobs.h/.c` — COBS encode/decode (Cheshire & Baker) com checagem de overflow de saida e deteccao
  de entrada malformada (nao confia que o buffer recebido do USB esteja bem formado).
- `usb_crc32.h/.c` — CRC32 software, poly `0x04C11DB7`/init `0xFFFFFFFF`/sem reflect/sem XOR final
  (= config de fabrica do periferico CRC do H7 alimentado byte a byte) — mesmo precedente do SHA256:
  software agora, hardware e' otimizacao futura, so' confirmar que a config bate antes de trocar.
  Validado contra o vetor de referencia publico do CRC-32/MPEG-2 (`"123456789"` -> `0x0376E6E7`).
- `usb_proto_frame.h/.c` — monta/valida o cabecalho `VER|TYPE|SEQ|CMD|LEN|PAYLOAD|CRC32` do
  Apendice A (sem o delimitador 0x00, isso fica pro leitor do fio).
- `usb_proto_dispatch.h/.c` — tabela comando->handler; nesta entrega so' `CMD_HELLO` e
  `CMD_GET_STATUS`, sem sessao/autenticacao (Fase 7.2). Todos os demais codigos do Apendice A ja'
  ficam reservados como `#define` comentados com a sub-fase que vai implementa-los (7.2 auth, 7.3
  comandos de controle, 7.4 telemetria, 7.5 arquivos, 7.6 parametros — destrava o ajuste fino de PID
  que o usuario pediu pra deixar pra depois, ver auditoria de 2026-10 mais acima —, 7.7 modo manual,
  7.8 calibracao via USB, 7.9 resto). `GET_STATUS` recebe os dados por snapshot injetado pelo
  chamador (`UsbProtoStatusSnapshot_t`), sem incluir `main.h`/`SystemRuntime_t` direto — mesmo padrao
  de injecao do `ControlLoop_Init()`.

Testes de host novos (`test_cobs.c`, `test_usb_crc32.c`, `test_usb_proto_frame.c`,
`test_usb_proto_dispatch.c`, adicionados a `test/host/run.sh`): roundtrip COBS com runs >254 bytes e
zeros misturados, overflow/malformado, vetor de CRC conhecido, frame truncado/CRC corrompido/payload
grande demais, HELLO/GET_STATUS com e sem snapshot disponivel. Todos passando. Build Debug completo
(ARM, `-Wextra -Wconversion -Wshadow -Wformat=2 -Werror`) limpo depois de acrescentar
`Core/Services/UsbProto/Inc` em `N_PRESSURE_INC_DIRS` (CMakeLists.txt) — o glob de fontes pega
arquivo novo automaticamente, mas o include path e' uma lista explicita por modulo, precisou do
acrescimo manual.

### Fase 7.1 (continuacao) — integracao com o hardware real, nunca testada em bancada (2026-10-14)

Usuario habilitou o middleware `USB_DEVICE` no `.ioc` e gerou ("Passo 0" do plano). Diff revisado
antes de tocar em qualquer coisa:

- `.ioc`: `USB_OTG_HS` saiu de dual-role (`OTG/Dual_Role_Device_FS`) para `Device_Only_FS`; novo IP
  `USB_DEVICE` com `VirtualModeHS=Cdc_HS`. Faz sentido — o papel Host nunca ia ser implementado (ver
  decisao em `hardware.md`), e o usuario aproveitou para simplificar o periferico pra Device puro em
  vez de manter o dual-role inerte.
- Consequencia em cascata, tudo coerente: `hal_hcd.c/.h` removidos (`HAL_HCD_MODULE_ENABLED` comentado
  em `stm32h7xx_hal_conf.h`), os 3 handlers de IRQ do OTG_HS em `stm32h7xx_it.c` agora so' chamam
  `HAL_PCD_IRQHandler` (antes faziam dispatch condicional PCD/HCD), `MX_USB_OTG_HS_HCD_Init()` e
  `hhcd_USB_OTG_HS` desapareceram de `main.c`/`main.h`.
- O handle `hpcd_USB_OTG_HS` e o MSP (`HAL_PCD_MspInit/MspDeInit` — clock HSI48, GPIO PA9
  VBUS/PA10 ID/PA11-12 DM-DP, NVIC) saem de `stm32h7xx_hal_msp.c` e passam a viver em
  `USB_DEVICE/Target/usbd_conf.c` — comportamento padrao do CubeMX quando o middleware USB_DEVICE
  entra, nao uma perda de configuracao (conferido lado a lado, nada faltando).
- Novos arquivos vendorizados: `USB_DEVICE/{App,Target}` (`usb_device.c`, `usbd_desc.c`,
  `usbd_cdc_if.c`, `usbd_conf.c`) e `Middlewares/ST/STM32_USB_Device_Library/{Core,Class/CDC}`;
  `cmake/stm32cubemx/CMakeLists.txt` ganhou os includes/sources/lib (`USB_Device_Library`) certos —
  nada manual necessario ali (e' gerado). A classe e' CDC **HS** (sufixo `_HS` nas funcoes/buffers —
  `CDC_Receive_HS`/`CDC_Transmit_HS`/`UserRxBufferHS`/`hUsbDeviceHS`), por causa do
  `VirtualModeHS=Cdc_HS` escolhido no `.ioc` (o PHY continua Full-Speed embutido; "HS" aqui e' so' o
  nome do IP `USB_OTG_HS`, nao a velocidade).
- Achado aceito, nao corrigido: o CubeMX inseriu a chamada `MX_USB_DEVICE_Init()` (fora de marcador
  USER CODE, portanto nao e' pra eu mexer) no **topo de `StartControlTask`**, nao de
  `StartUsbProtoTask` — escolha dele de qual task roda o init pos-kernel do middleware, nao
  configuravel por aqui. E' uma chamada unica antes do `for(;;)` da task (nao repete por iteracao),
  entao nao afeta o jitter do controle — mas se algum dia isso incomodar, so' tem efeito se o
  `.ioc` mudar a ordem/numero de tasks RTOS; nao vale a pena forcar via USER CODE.

Integracao implementada (C/host-testavel onde possivel, resto em `Core/Src/main.c` e
`USB_DEVICE/App/usbd_cdc_if.c` dentro de marcadores USER CODE):

- `Core/Services/UsbProto/{Inc,Src}/usb_rx_ring.h/.c` (novo): ring buffer de bytes SPSC sem lock
  (produtor = ISR via `CDC_Receive_HS`, consumidor = `StartUsbProtoTask`) — mesmo padrao "ISR so'
  enfileira, task processa" do `storage_task`. C puro, testavel no host (`test_usb_rx_ring.c`:
  roundtrip, pop com menos disponivel que o pedido, overflow descarta o excedente, wraparound do
  indice circular). Capacidade 1024 bytes (potencia de 2, mascara em vez de modulo).
- `usbd_cdc_if.c`, dentro de `USER CODE BEGIN 11` (`CDC_Receive_HS`): em vez de ecoar, copia os
  bytes recebidos pro `g_usb_rx_ring` (`extern`, definido em `main.c`) ANTES de re-armar
  `USBD_CDC_ReceivePacket` — tem que ser antes porque o CubeMX reusa o mesmo buffer
  (`UserRxBufferHS`) pra proxima recepcao.
- `main.c`: novo flag `BRINGUP_ENABLE_USB` (mesma filosofia dos outros `BRINGUP_ENABLE_*` — com a
  flag em 0 a task volta a ser idle-loop). `StartUsbProtoTask` com a flag em 1: drena o ring buffer
  byte a byte, acumula entre delimitadores `0x00`, roda `Cobs_Decode` -> `UsbProtoFrame_Parse`
  (rejeita frames que nao sejam `TYPE_REQ`) -> monta `UsbProtoStatusSnapshot_t` a partir de
  `g_control_runtime`/`g_rtc_status`/`g_storage_stats`/`g_control_last_error` ->
  `UsbProtoDispatch_Handle` -> `UsbProtoFrame_Build` -> `Cobs_Encode` -> um unico
  `CDC_Transmit_HS` (payload + delimitador `0x00` no MESMO buffer/chamada — duas chamadas separadas
  arriscavam a segunda ser descartada com `USBD_BUSY` se a 1a transmissao ainda nao tivesse
  terminado, quebrando o framing do lado do PC).
  - Buffers estaticos dimensionados em 256 bytes (nao os 1024 do limite teorico do protocolo) —
    suficiente para HELLO/GET_STATUS desta entrega; vai precisar crescer quando comandos de payload
    grande (FS_READ/PARAM_*, Fase 7.5+) entrarem. DTCM esta' em 93,90% de uso (chegou a 91,38% so'
    com a Fase 6) — motivo pra nao superdimensionar esses buffers antes de precisar de verdade.
  - `cycle_number` do snapshot fica fixo em 0 — nada no projeto rastreia um contador de ciclo
    hoje; nao e' bloqueante pro HELLO/GET_STATUS, mas precisa de uma fonte real antes da Fase 7.9
    (`GET_DIAG`) ou de qualquer streaming que dependa disso.

Build Debug ARM limpo (zero warnings) com os arquivos tocados; `test/host/run.sh` com o teste novo
passando junto dos demais (11 suites).

**Checkpoint de bancada: PASSOU (2026-10-14).** Novo script `tools/bench_usb_hello.py` (reimplementa
COBS+CRC32 em Python, espelhando `cobs.c`/`usb_crc32.c` byte a byte, validado antes contra o vetor
de referencia do CRC-32/MPEG-2 e um roundtrip COBS com zeros embutidos — ver mensagem da sessao).
Rodado contra a placa real na porta COM virtual:

```
--> HELLO (seq=1)
<-- status=OK protocol_version=1 device_id='myPRESSURE NP001' fw_version='0.6.0' role=USER
--> GET_STATUS (seq=2)
<-- status=OK system_state=1 pressure_mmhg=-114.8 setpoint_mmhg=40.0 rtc_valid=0 sd_mounted=1 active_error=0 cycle_number=0
```

Confirma de ponta a ponta: enlace fisico USB CDC (middleware `USB_DEVICE`, classe CDC HS) + ring
buffer de recepcao (ISR -> `usbProtoTask`) + COBS decode + validacao de frame + CRC32 + dispatch +
COBS encode + `CDC_Transmit_HS` + CRC32 verificado do lado do PC. HELLO devolveu `DEVICE_ID`/
`FIRMWARE_VERSION` corretos (`fw_version.h`). GET_STATUS devolveu valores plausiveis para o estado
atual do bring-up: `rtc_valid=0` (calendario ainda nao inicializado nesta bancada — consistente,
nao e' bug do protocolo) e `sd_mounted=1` (cartao montado, bate com `g_storage_stats`).

**Observacao fora do escopo do protocolo USB, registrada mas NAO investigada agora**:
`pressure_mmhg=-114.8` e' fisicamente implausivel (fora da faixa esperada em repouso/atmosferica) —
pode ser calibracao do ADC/EEPROM ainda no default de fabrica nesta bancada especifica, sensor
desconectado, ou outra causa no caminho `ADC_Acq`/`Control_Core` ja existente antes desta fase; o
papel do `GET_STATUS` aqui foi so' expor o valor que `g_control_runtime->pressure_display` ja' tinha
no momento do request, nao calcula nada por conta propria. Investigar se/quando isso importar para
o ensaio real (nao e' o foco desta sub-fase).

Comandos alem de HELLO/GET_STATUS (autenticacao, controle, arquivos, parametros, modo manual,
calibracao) continuam fora desta entrega — ver sub-fases 7.2-7.10 documentadas em
`usb_proto_dispatch.h`. Fase 7.1 (framing + bring-up do CDC + 1o checkpoint de bancada) esta'
**concluida**.

### Fase 7.2 — Autenticacao USB (sessoes USER/DEV), nunca testada em hardware (2026-10-14)

Implementa AUTH_CHALLENGE/AUTH_RESPONSE/AUTH_LOGOUT (Apendice A) — desafio-resposta
HMAC-SHA256(chave_dev, nonce||serial) que eleva a sessao de USER a DEV. Nenhum comando de
controle/parametros ainda existe (Fases 7.3+), entao nada *perigoso* e' alcancavel como DEV nesta
entrega — o objetivo foi so' a mecanica de sessao em si, correta e testada.

**Duas decisoes de design (documentadas e aceitas antes de implementar, ver plano desta sessao)**:
1. **"serial" do Apendice A = UID de 96 bits do STM32H7** (`UID_BASE`, 12 bytes, fabrica, zero
   provisionamento) — `DEVICE_ID` (`fw_version.h`) e' nome de produto, igual em toda unidade, nao
   serve pra vincular o HMAC a UM aparelho. **Mudou o payload do HELLO** (Fase 7.1): 31 -> 43 bytes
   (12 bytes de serial acrescentados no fim). `tools/bench_usb_hello.py` e os testes de host
   atualizados junto.
2. **Nonce por software** (`PortDWT_GetCycles()` + `HAL_GetTick()` + contador, mistura tipo LCG) —
   periferico `RNG` nao habilitado no `.ioc`. Mesmo precedente de `usb_crc32.c`/`sha256.c` (software
   agora, hardware e' otimizacao futura). Nao e' CSPRNG — documentado no codigo
   (`fill_weak_random_nonce`, `main.c`), proporcional a' postura de seguranca do resto do projeto
   (chave em EEPROM I2C comum, sem elemento seguro).

Novos modulos (C puro, host-testavel, mesmo padrao de `sha256.c`):
- `hmac_sha256.h/.c` — HMAC-SHA256 (RFC 2104) sobre `Sha256_*`. Testado contra os vetores do RFC
  4231 (casos 1, 2, e o de chave >64B que forca hashear a chave primeiro).
- `usb_proto_auth.h/.c` — sessao USER/DEV: papel atual, nonce pendente + instante de emissao
  (expira em 10 s), comparacao de HMAC em tempo constante, nonce de uso unico (consumido em
  sucesso OU falha — sem retry sem challenge novo). `dev_key_valid=0` -> `AUTH_RESPONSE` falha
  sempre (fail-safe, nunca serve "quase certo"). `now_ms`/bytes do nonce injetados pelo chamador —
  sem HAL, testavel no host com vetores sinteticos.

Mudancas em modulos existentes:
- `usb_proto_dispatch.h/.c`: `UsbProtoRole_t`; `UsbProtoDispatchCtx_t` ganhou `device_serial`,
  `auth`, `now_ms`, `challenge_random`. 3 handlers novos com checagem de papel (CHALLENGE/RESPONSE
  so' em sessao USER, LOGOUT so' em sessao DEV — `SEM_PERMISSAO` senao, igual ao resto do Apendice
  A). `handle_hello()` agora reporta o papel real (antes hardcoded 0=USER) e anexa o serial.
- `eeprom_storage.h`: nova regiao (0x0500+) para a chave DEV, com magic/versao PROPRIOS —
  independente do magic/versao de `SystemConfig_t` (a chave nao pode se perder so' porque o layout
  de config mudou de versao). `eeprom_storage_io.h/.c`:
  `EEPROM_Storage_{Load,Save}DevKey()`.
- `main.c`: le o UID 1x no boot (`read_device_uid`, registrador de CPU, sem HAL); carrega a chave
  da EEPROM (`g_dev_key`/`g_dev_key_valid`) — **1a vez que o bring-up fala com a EEPROM I2C de
  verdade** (antes, so' `EEPROM_Storage_LoadDefaults()` em RAM, sem tocar hardware; nunca testado
  em bancada ainda); inicializa `g_usb_auth_session`. Novo flag `BRINGUP_PROVISION_DEV_KEY` (0 por
  padrao) — liga 1x pra gravar a chave de `dev_key_secret.h` (nunca comitado — ver
  `.gitignore`/`dev_key_secret.h.example`/`tools/gen_dev_key.py`) na EEPROM, depois volta a 0.
  `StartUsbProtoTask` preenche o `ctx` novo e, se a resposta vier `SEM_PERMISSAO` ou
  `NAO_AUTENTICADO`, grava uma linha de auditoria via `StorageTask_LogAudit()` (regra do Apendice A:
  "comando com papel insuficiente... o evento e' gravado no log"). `seq` desse log e' um contador
  local em RAM (placeholder) — nao e' a sequencia oficial do log encadeado entre reboots; revisitar
  quando essa sequencia oficial existir (nenhum outro lugar do projeto chama `StorageTask_Log*()`
  ainda, entao nao ha' uma convencao estabelecida para quebrar).

Testes de host novos/atualizados: `test_hmac_sha256.c`, `test_usb_proto_auth.c` (challenge->response
valido eleva a DEV, HMAC errado rejeita, nonce expirado rejeita, nonce consumido nao repete, sem
chave sempre falha, logout sem sessao DEV rejeita), `test_usb_proto_dispatch.c` (HELLO com serial,
fluxo completo HELLO->CHALLENGE->RESPONSE->HELLO(role=DEV)->LOGOUT via dispatch, papel incorreto em
CHALLENGE/RESPONSE/LOGOUT). 13 suites de host passando. Build Debug ARM limpo (zero warnings) —
**achado de processo**: precisou reconfigurar o CMake (`cmake --preset Debug`) depois de criar os
`.c` novos antes de religar — o link falhou com "undefined reference" na 1a tentativa porque o
`file(GLOB_RECURSE ...)` so' roda na configuracao, nao no build incremental (ja documentado no
comentario do `CMakeLists.txt`, mas vale reforcar: sempre reconfigurar apos novo arquivo). DTCM em
93,98% (vs. 93,90% ao fim da Fase 7.1) — folga ficando curta, buffers novos tem que continuar
enxutos.

Tambem corrigido durante o desenvolvimento (achado no proprio processo, nao pelo usuario): o
primeiro `test_hmac_sha256.c` tinha o tamanho de 2 dos 3 vetores do RFC 4231 errado por contagem
manual (29/56 em vez de 28/54) — lia 1-2 bytes depois do fim do literal C (UB silenciosa,
nao-deterministica entre builds). Trocado por `strlen()` nos literais de teste pra eliminar essa
classe de erro.

**Ainda NAO testado em hardware** — depende de bancada com `BRINGUP_PROVISION_DEV_KEY=1` por uma
vez (grava a chave gerada por `tools/gen_dev_key.py` na EEPROM) antes de rodar
`tools/bench_usb_hello.py --cmd auth --dev-key-hex <chave>`. `AUTH_EXPIROU` (expirar sessao DEV por
inatividade via evento assincrono) fica pra Fase 7.4, quando o mecanismo de EVT existir — por
enquanto a sessao DEV so' cai de volta a USER por `AUTH_LOGOUT` explicito ou reboot.

### Fase 7.2 (achado de bancada) — EEPROM I2C travando o boot em loop de reset (2026-10)

1o teste em hardware: com `BRINGUP_ENABLE_USB=1` e `BRINGUP_PROVISION_DEV_KEY=1`, a placa ficou
reiniciando sozinha. Suspeita (nao confirmada ainda — sem osciloscopio/logic analyzer no barramento
ate' agora): `EEPROM_Storage_Init()`/`EEPROM_Storage_{Load,Save}DevKey()` rodam dentro de "USER CODE
BEGIN RTOS_QUEUES" — depois de `osKernelInitialize()`, mas ANTES de qualquer `osThreadNew()` e de
`osKernelStart()`. Se `HAL_I2C_Mem_Read`/`Mem_Write` travarem (barramento sem a EEPROM respondendo,
ou travado por falta de pull-up/fiacao) por mais tempo do que o IWDG tolera (~8,2s,
`hiwdg1.Init.Reload=4095`/`Prescaler=64`), main() nunca chega a `osKernelStart()` — nenhuma task
(inclusive `safetyTask`, que refresca o IWDG) chega a rodar, e o watchdog reseta o chip. Essa e' a
MESMA familia de bug ja' documentada uma vez neste arquivo pra' `StorageTask_InitQueue()` (algo
rodando fora de hora, antes do kernel estar de pe', deixando `HAL_Delay()`/`uwTick` presos) — ainda
nao confirmado se e' exatamente isso ou um problema real de hardware no barramento/EEPROM (nunca
testado antes desta sessao, nem no caminho de producao "morto" que ja' chamava
`EEPROM_Storage_Init()` ha' mais tempo).

**Mitigacao aplicada**: todo o caminho que toca `EEPROM_Storage_Init()`/`LoadDevKey()`/`SaveDevKey()`
foi isolado atras de uma flag PROPRIA, `BRINGUP_ENABLE_EEPROM_DEVKEY` (default **0**) — separada de
`BRINGUP_ENABLE_USB` e de `BRINGUP_PROVISION_DEV_KEY` (que agora exige a nova flag tambem). Com
`BRINGUP_ENABLE_EEPROM_DEVKEY=0`, `g_dev_key_valid` fica sempre 0 e **nenhum I2C e' tocado** por esse
caminho — o resto do protocolo USB (HELLO/GET_STATUS/framing da Fase 7.1, e a mecanica de sessao da
Fase 7.2: `AUTH_RESPONSE` so' nega com `NAO_AUTENTICADO`, sem travar nada) continua testavel
normalmente. `BRINGUP_PROVISION_DEV_KEY` tambem foi devolvido a 0.

**Pendente antes de religar `BRINGUP_ENABLE_EEPROM_DEVKEY`**: confirmar em bancada que o barramento
I2C1/EEPROM respondem de verdade (scan de endereco, osciloscopio/logic analyzer em SCL/SDA, ou um
teste isolado so' do I2C fora do caminho de boot) — igual ao resto do bring-up deste projeto, "uma
peca de cada vez" antes de reativar.

## LSE — causa provavel encontrada (2026-10-17): CSS do LSE armado durante a partida do cristal

- **Sintoma**: com LSE ligado no CubeMX (drive High + CSS do LSE), a placa nao liga / fica em loop de
  reset. Mesmo padrao das duas falhas anteriores (Low e Medium High), atribuidas ao cristal.
- **Causa (software)**: `SystemClock_Config()` liga o LSE e, no fim, `HAL_RCCEx_EnableLSECSS()`.
  Depois, `MX_RTC_Init()` -> `HAL_RTC_MspInit()` -> `HAL_RCCEx_PeriphCLKConfig(RTC=LSE)`: como o
  `RTCSEL` do dominio de backup estava em LSI (ou vazio), a HAL reseta o dominio de backup e
  restaura o `RCC_BDCR` inteiro de uma vez — `LSEON` **e** `LSECSSON` juntos, com o cristal parado.
  O RM0468 exige `LSECSSON` so' depois de `LSERDY`. O CSS acusa falha (`LSECSSD`), que fica travada
  ate' outro reset do dominio: o RTC fica sem clock, `HAL_RTC_Init()` estoura o timeout,
  `Error_Handler()`, IWDG reseta — e como `RTCSEL` ja' ficou em LSE, o proximo boot nao reseta o
  dominio e repete a falha para sempre. Nas duas tentativas anteriores o CubeMX tambem tinha ligado
  o CSS do LSE junto (ver §2.3).
- **Corrigido (sobrevive a regeneracao, so' USER CODE + Services)**:
  - `RtcService_ConfigureClock()` substitui o `PeriphCLKConfig(RTC)` gerado (USER CODE
    `RTC_MspInit 0` + `return`): troca de fonte so' quando precisa, LSE partido **sem** CSS,
    espera de ate' 3 s alimentando o IWDG, CSS religado so' depois de `LSERDY`; se o cristal nao
    partir, cai para LSI e o boot segue (`RtcService_CheckAtBoot` acusa `LSE_NOT_READY`).
    O registro de HardFault (BKP0..12) e' preservado quando o reset do dominio e' inevitavel.
  - `RtcService_RecoverLseFailureEarly()` antes de `SystemClock_Config()`: limpa um `LSECSSD`
    travado (destrava placas que ja' ficaram presas no loop).
  - `NMI_Handler` (CSS do HSE / ECC): `Error_Handler()` (bomba off, valvulas abertas) no lugar do
    `while(1)` com os atuadores no ultimo estado.
  - Diagnostico: `g_rtc_clock_info` (Live Watch) — `lse_ok`, `lse_startup_ms`,
    `lse_css_failure_seen`, `backup_domain_reset`, `bdcr_at_entry`.
- **Risco que continua**: com o LSE ligado no CubeMX, se o cristal realmente nao oscilar,
  `SystemClock_Config()` (gerado) espera 5 s e cai em `Error_Handler()` antes do IWDG. Para eliminar
  isso de vez: CubeMX com LSE desligado e RTC em LSI — o `RtcService_ConfigureClock()` liga o LSE
  sozinho com fallback, independente do que o CubeMX pedir.
- **Pendente de bancada**: confirmar com `g_rtc_clock_info` apos power-on frio.

## HardFault no power-on / resets repetidos ao energizar — ECC da AXI SRAM nao inicializado (2026-10-17)

- **Evidencia (Fault_Manager, Live Watch)**: `g_boot_rsr = 0x01420000` (SFTRSTF+PINRSTF+CPURSTF =
  reset por software do Fault_Manager), `g_boot_fault_pending = 1`, `cfsr = 0x400` (IMPRECISERR),
  `hfsr = 0x40000000` (FORCED), `pc = 0x08023916` = instrucao logo apos o `DSB` de
  `SCB_CleanDCache_by_Addr()` dentro de `disp_flush()` (lv_port_disp.c), `r12 = 0xA5A5A5A5`
  (pilha de tarefa FreeRTOS).
- **Causa**: a AXI SRAM (RAM_D1) tem ECC por palavra de 64 bits, aleatorio no power-on.
  `.dma_buffer` (buf_1/buf_2 do LVGL, buffer do ADC) e `.fatfs_dma_buffer` sao NOLOAD e nunca eram
  escritos inteiros; as escritas de 16 bits do LVGL (RGB565) viram leitura-modifica-escrita, a
  leitura acha ECC invalido -> erro de barramento imprecise, acusado na barreira seguinte. O reset
  por software preserva a RAM, entao cada tentativa deixava mais palavras validas ate' a aplicacao
  "pegar" — os "varios resets antes de iniciar". Com depurador quase nunca aparecia (RAM ja'
  inicializada pelas sessoes anteriores). E' tambem a causa provavel do IMPRECISERR intermitente
  em `circ_calc_aa4` registrado como problema aberto (DISDEFWBUF nao o tornava preciso porque o
  MPU region 0 cobre todo o mapa — DISDEFWBUF so' vale para o mapa padrao).
- **Corrigido**: `PortRamEcc_InitAxiSram()` (Core/Bsp/Port) como primeira linha de `main()` (USER
  CODE 1): zera toda a AXI SRAM com `STRD` alinhado (palavra de ECC inteira), tamanho lido de
  `FLASH_OPTSR2_CUR.TCM_AXI_SHARED`. Confirmado no disassembly Debug e Release (`strd`, sem
  `memset`). D2/D3 SRAM nao sao usadas hoje — inicializar tambem se passarem a ser.
- **Pendente de bancada**: power-on frio varias vezes; `g_boot_rsr` deve mostrar PORRSTF (bit 23)
  e `g_boot_fault_pending = 0`.
- **Atualizacao (mesmo dia)**: so' a AXI SRAM nao bastou — o HardFault continuou (PC no laco de
  `SCB_CleanDCache_by_Addr` do `disp_flush`, CFSR=0x400). Com `DIAG_PRECISE_BUSFAULT=1` (AXI SRAM e
  perifericos strongly-ordered via MPU) o fault **continuou IMPRECISERR**, provando que a escrita
  ruim nao ia para AXI nem perifericos. Resta a DTCM (ECC de 32 bits): o trecho `_end`..`_estack`
  (~11,5 KB: heap do newlib + MSP, a pilha de TODAS as ISRs depois do scheduler) nunca era escrito.
  Uma ISR gravando byte/meia-palavra ali dispara o erro, atribuido ao codigo interrompido (o laco
  longo do flush). Corrigido com `PortRamEcc_InitDtcmFree()` logo apos `PortRamEcc_InitAxiSram()`.
  `DIAG_PRECISE_BUSFAULT` voltou a 0 (fica no codigo para a proxima investigacao). Pendente de
  bancada.
- **Atualizacao 2 (mesmo dia)**: com AXI e DTCM inicializadas o fault continuou, SEMPRE dentro do
  laco de `SCB_CleanDCache_by_Addr()` do `disp_flush`, em iteracao aleatoria (`r3` = endereco do
  buffer `0x240009C0`/`0x24000A60` ou tamanho restante). A D-Cache nunca e' ligada neste projeto
  (so' `SCB_EnableICache()`), mas nunca era invalidada: apos o power-on tags/valido/sujo/dados sao
  indefinidos e a manutencao por endereco operava sobre lixo (linha aleatoria "suja" casando com o
  endereco -> write-back -> erro imprecise). Corrigido com `SCB_InvalidateDCache()` no inicio de
  `main()` (USER CODE 1). As inicializacoes de ECC (AXI/DTCM) continuam — sao exigencia do H7 de
  qualquer forma. Pendente de bancada.

## Atuadores ligados durante o reset / zero do sensor errado no boot (2026-10-17)

- **Sintoma**: bomba, valvulas, backlight e buzzer ligam ao energizar, durante a gravacao e com o
  botao de RESET **segurado**, ate' a aplicacao assumir. Com o tubo conectado, a bomba a 100% nesse
  intervalo deixa pre-pressao, que virava o zero do sensor (todas as medidas seguintes erradas).
- **Diagnostico**: com NRST em nivel baixo nenhum codigo roda e todos os GPIOs do H7 ficam em alta
  impedancia sem pull interno (os de interesse nao sao pinos de JTAG). Atuadores ligando nesse
  estado = **problema de hardware** (pull-down nao efetivo, driver com logica invertida, ou entrada
  do driver puxada para cima por outro caminho). Firmware/.ioc nao age durante o reset. Testado
  pelo usuario: voltar os pinos para push-pull sem pull nao mudou nada (open-drain + pull-up, que
  estava no .ioc, so' piorava: nivel "alto" virava divisor fraco com o pull-down externo).
- **Mitigacoes de firmware**:
  - `PressureCore`: leitura abaixo do zero (margem 0,1 kPa) faz o zero descer rapido ate' a
    leitura (`PRESSURE_ATM_DOWN_*`, com trava ate' alcancar). O zero do boot alto se corrige
    sozinho assim que a pressao escoa pelas valvulas abertas em IDLE. Teste de host novo
    (`test_baseline_recovers_from_prepressurized_boot`).
  - Backlight: `ST7789_Init()` preenche a RAM de video de preto antes do Display ON; o backlight so'
    acende depois (`ST7789_SetBacklight()` em `lv_port_disp_init()`), nao mais em `main()` antes do
    display existir.
- **Pendente (hardware)**: medir, com RESET segurado, a tensao no pino do MCU e na entrada de cada
  driver.
- **Causa confirmada (usuario, 2026-10-17)**: os atuadores passam por um buffer **SN74HCT541**.
  Com o MCU em reset (GPIOs em alta impedancia) a entrada do 541 ficava flutuando (~0,48 V medido)
  e a saida ia a nivel alto. Pull-down adicionado na entrada da bomba (placa rev 1): bomba nao
  liga mais no power-on. Valvulas/backlight/buzzer ainda piscam brevemente — aceito ate' a proxima
  revisao de hardware.

## Data/hora voltava ao padrao a cada boot (2026-10-17)

- **Causa (bug da correcao do LSE do mesmo dia)**: quando o LSE nao partia em 3 s e o RTC ficava em
  LSI, `RtcService_ConfigureClock()` via no boot seguinte "RTCSEL=LSI != LSE" e resetava o dominio
  de backup para tentar o LSE de novo — apagando calendario e o magic de BKP13, e `MX_RTC_Init()`
  regravava a data padrao. Em loop, a cada boot.
- **Corrigido**: testa o LSE primeiro SEM resetar nada; reseta o dominio so' quando e' obrigatorio
  (trocar LSI->LSE com o LSE comprovadamente pronto, RTCSEL preso em outra fonte, ou LSECSSD
  travado); nesses casos TR/DR sao salvos antes e regravados por
  `RtcService_RestoreSavedCalendar()` em `MX_RTC_Init()` (USER CODE Check_RTC_BKUP).
- **Limite fisico**: se o equipamento for desligado da energia sem bateria boa no VBAT, o dominio de
  backup inteiro perde alimentacao e a hora se perde de qualquer forma; com o RTC em LSI (LSE sem
  partir) o relogio tambem para enquanto o equipamento esta' desligado (LSI nao roda no VBAT).

## Valvula de alivio: pulso + acomodacao (2026-10-17)

- **Achado de bancada**: ao abrir a valvula perto do setpoint a pressao lida caia ~20 mmHg e, ao
  fechar, subia rapido passando do setpoint de novo. Causa provavel: queda LOCAL na tubulacao perto
  da valvula/sensor (o manguito, maior, continua cheio) — o controle reagia a essa leitura
  transitoria (fechava cedo, o PID ligava a bomba, a reequalizacao passava do alvo).
- **Mudanca (control_core.c)**: alivio por pulso de duracao proporcional ao excesso
  (`RELIEF_MS_PER_MMHG` = 10 ms/mmHg, 20..150 ms), abre com +1/2 banda (pressao filtrada), depois
  `RELIEF_SETTLE_MS` = 400 ms de acomodacao antes de reavaliar. Durante pulso+acomodacao: bomba
  off, integrador do PID congelado, STABILIZING nao volta para INFLATING e NAO avanca para
  STABILIZED (so' estabiliza com |erro| <= banda fora da janela — bug encontrado pelo teste
  cycle_stats ao introduzir a janela).
- **Testes**: limites provisorios de overshoot do simulador afrouxados (12 -> 30 mmHg manguito
  pequeno, 2 -> 6 mmHg grande) por decisao do usuario: a valvula do modelo sangra devagar e nao
  representa a real; o valor que vale vem da bancada. cycle_stats agora aciona o pedal 500 ms
  depois de STABILIZED (antes era um tick fixo).

## Bancada 2026-10-21 — EEPROM/chave DEV, RTC no power-cycle, DTCM

### EEPROM travando o boot: tick do HAL parado + falta de pull-up no I2C1 (RESOLVIDO, validado em bancada)

Fecha o achado "Fase 7.2 (achado de bancada)" acima. Eram **dois** problemas sobrepostos:

1. **Software — tick do HAL parado antes do `osKernelStart()`.** O FreeRTOS deixa o BASEPRI
   mascarando as IRQs de prioridade >= `configMAX_SYSCALL_INTERRUPT_PRIORITY` (5) desde a criacao
   do 1o objeto do kernel (aqui, a fila de `StorageTask_InitQueue()` em `RTOS_QUEUES`) ate' o
   escalonador partir — comportamento documentado do port, de proposito. O TIM6 (base de tempo do
   HAL, prioridade 15) fica mascarado junto: `uwTick` para. Com isso `HAL_Delay()` (ciclo de escrita
   da EEPROM) e os timeouts de `HAL_I2C_Mem_*` nunca expiram — qualquer falha de I2C virava loop
   infinito e o IWDG resetava em ~8,2 s. Confirmado pelo call stack de bancada (preso em
   `I2C_WaitOnTXISFlagUntilTimeout`). E' tambem a causa, nunca isolada na epoca, do bug antigo do
   `StorageTask_InitQueue()` travando `HAL_Delay()` dentro de `ST7789_Init()`.
   **Correcao**: carga/provisionamento da chave DEV movidos para o fim do ramo de bring-up de
   `USER CODE 2` (antes de `osKernelInitialize()`, com o tick rodando). Nova variavel de diagnostico
   `g_eeprom_i2c_error` (= `hi2c1.ErrorCode` apos a carga). **Regra geral**: nada que dependa de
   `HAL_GetTick()`/`HAL_Delay()` pode rodar entre `osKernelInitialize()` e `osKernelStart()`.
2. **Hardware — SDA/SCL sem pull-up.** Com o tick rodando, a falha virou `ErrorCode=0x20`
   (timeout: o I2C1 nem colocava o endereco no barramento). Resolvido pelo usuario no CubeMX:
   PB8/PB9 com `GPIO_PULLUP` interno. Ver `hardware.md` (pull-up interno e' fraco para 400 kHz).

Resultado de bancada: `PROVISION=1` grava a chave, com `PROVISION=0` `g_dev_key_valid` continua 1
apos reboot; `tools/bench_usb_hello.py --cmd auth` com a chave certa eleva para DEV e o LOGOUT volta
para USER; chave errada → `NAO_AUTENTICADO`. **Fase 7.2 validada em bancada.**

### Status do RTC nao era reavaliado apos ajuste de hora pela IHM (RESOLVIDO, validado)

`RtcService_CheckAtBoot()` so' rodava no boot; ajustar a hora na IHM gravava o RTC mas
`RtcService_GetFlags()` continuava com o resultado do boot (ex.: `NEVER_SET`) — IHM e `GET_STATUS`
seguiam dizendo "calendario nao inicializado" ate' o reset. Nova `RtcService_ReevaluateAfterSet()`,
chamada por `UiBackend_SetDateTime()`; `GET_STATUS` passou a ler `RtcService_GetFlags()` em vez da
copia de boot `g_rtc_status`.

### Hora voltava a 01/01/2000 a cada power-cycle, com bateria boa (RESOLVIDO, validado)

Diagnostico de bancada apos power-cycle: `g_rtc_clock_info = {lse_ok=1, backup_domain_reset=1,
lse_css_failure_seen=1, lse_startup_ms=0, bdcr_at_entry=0x3B}`. Ou seja: no inicio do `main()` o
`LSECSSD` estava ligado → `RtcService_RecoverLseFailureEarly()` resetou o dominio de backup; logo
depois o LSE partiu imediatamente (o cristal funciona). O VBAT esta' bom: o proprio `LSECSSD` e'
um bit do dominio de backup e sobreviveu ao desligamento.

- **Bug de firmware**: antes do reset do dominio, `rtc_service_backup_domain_reset()` salvava a hora
  lendo `RTC->TR/DR` com `BYPSHAD=0` — os registradores-SOMBRA, que apos reset de sistema valem o
  valor de reset (00:00:00, 01/01/2000) ate' o RTCCLK resincronizar (RSF). Sem LSE nao ha' RTCCLK:
  o "calendario restaurado" era sempre o default. Corrigido: leitura com `RTC_CR.BYPSHAD=1`
  (contadores direto), repetida ate' duas leituras baterem.
- **Causa raiz**: o CSS do LSE dava **falso alarme** na transicao de alimentacao. Teste com
  "CSS on LSE" desligado no CubeMX (`RCC.EnableCSSLSE` removido, sem
  `HAL_RCCEx_EnableLSECSS()`): a hora avancou corretamente durante o tempo desligado → o LSE roda
  normalmente no VBAT. **Decisao: CSS do LSE fica desligado.** A confianca no calendario continua
  coberta por `LSERDY`, magic em `BKP13` e plausibilidade da data (`rtc_validity.c`). O caminho de
  recuperacao de `LSECSSD` em `rtc_service.c` permanece (inofensivo sem o CSS, util se for religado).

### DTCM a 97,9%: .bss da IHM movido para RAM_D1 (validado)

Nova secao `.ui_bss (NOLOAD)` em `STM32H723xG_flash.ld`, antes de `.bss`, recolhendo o `.bss` de
`ThirdParty/lvgl`, `App/HMI_UI`, `App/HMI_Port` e `Bsp/LvglPort` pelo caminho do objeto (sem editar
o LVGL vendorizado). O grosso era o heap interno do LVGL (`work_mem_int`, 64 KB). Zerada por
`PortRamEcc_InitAxiSram()` no inicio de `main()` (mesma premissa do `.dma_buffer`). DTCMRAM
97,92% → 47,02%; RAM_D1 5,05% → 25,41%. IHM sem diferenca perceptivel na bancada. A pilha da
`uiTask` (8 KB, declarada pelo CubeMX fora de USER CODE) continua em DTCM.

### Regeneracao do `.ioc` revisada (2026-10-21)

Diff conferido: supply LDO e VOS0 mantidos, clock inalterado (HSE 25 MHz /2 ×32 /1), USB em
`Device_Only_FS` (MSP do PCD agora em `USB_DEVICE/Target/usbd_conf.c`, IRQs OTG prioridade 5),
PB8/PB9 com pull-up, `uiTask` com 2048 palavras de pilha, CSS do LSE removido. Bloco `PCC.*`
(calculadora de consumo do CubeMX) e' inofensivo.

## Fase 7.8 — Calibracao do sensor (2026-10-22/24): implementada, NAO validada em bancada

Build limpo e testes de host OK (`calibration`, `params`, `pressure_core`, `usb_proto_dispatch`).
Implementado: `Services/Calibration` (reta por minimos quadrados de 3-8 pontos, sanidade de
escala/offset/linearidade/estabilidade; verificacao de 2 pontos da IHM com 3 faixas de erro),
`App/Cal_Port/cal_manager` (aplica coeficientes, grava `Cal_Record_t` na EEPROM com CRC, log de
auditoria antes/depois), comandos USB `CAL_START/POINT/APPLY/ABORT` (so' DEV), tela de verificacao
em Ajustes e `tools/bench_usb_hello.py --cmd cal`.

**TODO(BANCADA) — pendente: sem manometro de referencia (2026-10-24). Usuario decidiu seguir para
a proxima fase e voltar a isto depois.** Checklist quando o manometro estiver disponivel:
1. `--cmd cal` com 3+ pontos (ex.: 0/80/160 mmHg) via modo manual + V3: `CAL_APPLY` OK, erro
   residual coerente com o manometro, coeficientes sobrevivem ao reboot (EEPROM).
2. Reprovacoes: ponto repetido (CONFLITO), referencia fora de faixa, pressao variando (OCUPADO).
3. Verificacao pela IHM (2 pontos): as tres faixas (sem mudanca / corrige sozinho / alerta de
   assistencia), e que o alerta nao altera a calibracao.
4. Log de auditoria no SD com valores antes/depois de cada aplicacao.

## Teste de vazamento e calibracao: requisitos revistos pelo usuario (2026-10-31), ADIADOS

Os dois ensaios dependem do controle estavel: ficam para quando a bancada estiver funcionando bem.
Isto substitui o fluxo "modo manual + V3" do checklist da Fase 7.8 acima.

**Teste de vazamento (requisito):** subir ate' uma pressao conhecida, estabilizar nela, desligar a
bomba e observar. Aprova somente se (pressao estabilizada - pressao apos o tempo definido) nao
passar do limite pre-estabelecido.

**Calibracao (requisito):** o ensaio leva sozinho a uma pressao conhecida e estabiliza; o usuario
acompanha no manometro, informa o valor aferido e o firmware ajusta para esse valor.

**TODO(BUG) — falso APROVADO (achado por leitura de codigo, ainda nao reproduzido em bancada):**
- O veredito so' existe na IHM (`ui_update_leak_panel()`): QUALQUER saida do estado LEAK_TEST calcula
  APROVADO/REPROVADO pela queda. Falha nao e' distinguida de teste concluido: E001 (FAULT), timeout de
  `reach_timeout_ms` e fim normal caem no mesmo caminho. Sem queda medida = APROVADO.
- Alvo padrao 180 mmHg com P_MAX_ABS 185: margem de 5 mmHg, facil de estourar por inercia. Causa
  provavel do sintoma "bomba a 100%, desliga logo e aprova" (confirmar `last_error` na bancada).
- `handle_state_leak_test()` usa o `run_pid_iteration()` antigo de `control_loop.c`, nao o
  Control_Core; passa para HOLD 10 mmHg ANTES do alvo e sem estabilizar; `max_drop_mmhg` nao e'
  avaliado no firmware; nao ha' registro no log de auditoria.

## Regulacao por velocidade: bancada do manguito grande (2026-10-31)

Manguito grande dentro de um copo, sem pessoa. Curvas por `tools/bench_characterize.py` (modo manual)
e ensaios por `tools/bench_cycle.py`; CSVs em `build/bench/` (nao versionado).

**Medido:** subida a 100% em duas fases (~60 mmHg/s ate' ~70 mmHg, depois ~11 mmHg/s); leitura ~8 mmHg
acima da pressao assentada com a bomba ligada (120 -> 112 mmHg em 1 s ao parar, depois ~0,6 mmHg/s);
V1 tira ~8 mmHg ja' com 30 ms; V2 tira 0,2/1,6/3,6/7,2 mmHg com 30/60/120/250 ms; V3 nao alivia nada
(saida tampada sem o manometro); bomba sobe desde 15% em regime; rajada de 120 ms as vezes nao rende.

**Mudancas em Control_Core:** velocidade pedida = erro/tempo, potencia normalizada pela taxa ATUAL a 100%;
rajadas abaixo do piso com duracao aprendida; alivio fino na V2 com pulso aprendido, V1 so' para excesso
grande; reposicao por rajadas na manutencao; saida de STABILIZED pela pressao filtrada. E013 agora soma a
queda com a bomba parada entre rajadas (as rajadas escondiam a queda) e 3 saidas por baixo da banda no
ciclo tambem sao E013. `veloc.ativa=0` volta ao PID. Parametros novos 0x0306-0x0308, 0x0408-0x040F.

**Pendente:**
- TODO(BANCADA): manguito pequeno, objetivo da mudanca, ainda nao testado em hardware.
- TODO(BANCADA): alivio pela V2 e aprendizado do pulso nao atuaram na bancada (nenhum overshoot,
  mesmo forcado); so' validados no simulador.
- TODO(BUG): EEPROM deste equipamento guarda `vaz.queda=1`, `valv.ms_por_mmhg=10`, `valv.pulso_max=150`,
  que prevalecem sobre os novos padroes. Com queda natural de ~2 mmHg/janela, `vaz.queda=1` da' E013 falso.
- Limites de E013 (`vaz.queda=8`) vieram de manguito em copo; revisar em membro real.

## Regulacao por velocidade: bancada do manguito pequeno (2026-10-31)

Manguito pequeno no copo, sem pessoa. 100% chega a 100 mmHg em 0,9 s, mas a pressao cai para ~66 mmHg em
1 s ao parar (o ar se redistribui da tubulacao para o manguito) e tende a ~39 mmHg em 8 s.

**Achados que mudaram o controle:** pulso da V2 calculado para o manguito grande (225 ms) derrubou 40 mmHg;
partida do pulso agora escala pela subida medida (11 mmHg/s = `valv.ms_por_mmhg`). Rajada aprendida e' mantida
entre setpoints e corrigida proporcionalmente ao ganho. Referencia da queda do E013 espera 1 s apos a rajada
(medir antes contava a acomodacao como vazamento); 7 rajadas ou mais na janela tambem sao E013. Saida por
baixo da banda so' conta como vazamento com a rajada ja' no maximo.

**Resultado:** firmware final, `bomba.minimo=0.45`, `bomba.reposicao_t=400` em RAM, setpoints 60/80/100/120/150,
3 repeticoes, 20 s de manutencao: 15/15 ciclos sem erro e sem reentrada; pico lido +2,9 a +5,1 mmHg; pressao
assentada de -3,2 a +2,7 mmHg (-4,2 no 1o ciclo apos reset); 3 pulsos de alivio, todos na V2.

**Pendente:**
- TODO(BANCADA): repetir o firmware final no manguito grande (os parametros acima so' rodaram no pequeno).
- TODO(BANCADA): trocar de manguito sem reiniciar o equipamento, e vazamento real provocado (E013 validado
  so' no simulador).
- TODO: `bomba.minimo` e `bomba.reposicao_t` da EEPROM (0,3 / 800) prevalecem sobre os novos padroes.
- Picos lidos sao em boa parte da tubulacao durante a rajada; sem manometro nao ha' medida da pressao real.

## Regulacao por velocidade: firmware final no manguito grande, troca sem reset (2026-10-31)

`bomba.minimo=0.45` e `bomba.reposicao_t=400` gravados na EEPROM (seq 3). Manguito grande logo apos o pequeno,
sem reiniciar. Setpoints 60/80/100/120/150, 3 repeticoes, 20 s: 15/15 ciclos sem erro; 1 reentrada, no 1o ciclo
apos a troca; estavel em 4,2-7,9 s; pico lido +2,3 a +3,6 mmHg; pressao assentada -4,0 a +2,0 mmHg
(-6,4 no 1o ciclo apos a troca); nenhum pulso de alivio. A assentada passa um pouco da banda de 3 mmHg antes da
rajada de reposicao. Supera os TODO(BANCADA) de firmware final no grande e de troca sem reset; continua sem
validacao em bancada o E013 com vazamento provocado (usuario adiou em 2026-10-31).

## Fase 7.9 (parcial): GET_DIAG, SELFTEST e REBOOT (2026-10-31)

Comandos so' DEV. SELFTEST confere SD, RTC, EEPROM (chave DEV), sensor e zero, sem acionar bomba nem valvulas.
REBOOT e SELFTEST so' em STANDBY; o reset ocorre 500 ms depois da resposta e registra no log de auditoria.
`tools/bench_diag.py` le e valida. Bancada: tudo OK; sem DEV = SEM_PERMISSAO; durante ensaio = ESTADO_INVALIDO.

Valores lidos, a acompanhar: jitter maximo ~650-714 us no laco de 1 ms (nao subiu em 2 ciclos completos, origem
ainda nao isolada; pode ser o boot); pilha livre minima control=87, safety=85, audio=97 palavras; FreeRTOS heap 15144 B.

**Pendente da 7.9:** IDENT_TLAG (0x0130), que aciona a bomba.

## NC02 em todos os ensaios de bancada (2026-10-31)

Apontado pelo usuario: os ciclos relatados como "sem erro" nao tinham E0xx, mas eram Nao conforme. O platô exige
+-2% do alvo em min/max bruto (`CycleRecord_Evaluate`), e parte deles tambem passou de 10 s (NC04, mascarado pelo NC02).
`tools/bench_cycle.py` agora mostra o veredito do equipamento. Com `estab.banda=1.5` (RAM) e potencia de reposicao
escalada pelo alvo, manguito grande, 8 s: 9 de 10 NC02 e 1 NC05 (desinflar 2,14 s em 150 mmHg); nenhum NC00.

## Conformidade do plato: criterio na pressao do manguito (2026-10-31)

Decisao do usuario: os +-2% valem para a pressao no manguito. A estatistica do plato (media, min, max) ignora
350 ms apos cada rajada e o inicio da manutencao, pois nesse tempo o sensor ve o salto da tubulacao. O pico (<= 5%)
continua bruto. TODO(BANCADA): confirmar com manometro no manguito que o salto nao existe la'.

Banda de controle = 1,5% do alvo (limitada por estab.banda), reposicao sem espera na entrada da manutencao e potencia
escalada pelo alvo. E013: 4 saidas por baixo ou uma janela sem voltar ao plato. Sem isso a regulacao repunha o
vazamento em STABILIZING ate' o timeout de 180 s (pego no teste de host).

NC05 em 150 mmHg no manguito grande: desinflar ~2,1 s, com V3 sem saida e limite de 2 s.

Resultado do criterio acima (manguito grande, platô de 8 s, 3 repeticoes de 60/80/100/120/150, primeira passagem apos
reset): 8 NC00, 6 NC02 (60 x2, 80 x3, 100 x1) e 1 NC05 (150 mmHg, 2,05 s). Manguito pequeno ainda nao repetido com
esta versao. Tambem corrigido: reentrada em STABILIZED zerava a janela de vazamento e escondia vazamento continuo.

## STABILIZED so' com a pressao assentada (2026-10-31, ainda sem bancada)

Curvas de 80 mmHg (`build/bench/k4_*`): a leitura chegava ao alvo antes do manguito, caia ~2 mmHg depois de parar a
bomba e as rajadas da manutencao terminavam o enchimento dentro do plato (piso subindo de 77 a 80). STABILIZED agora
exige pressao na banda e bomba parada ha' 350 ms. Compilado e testado no host; nao gravado.

TODO(BANCADA) apos a troca de valvulas pelo usuario: repetir `bench_characterize.py` (valv.ms_por_mmhg,
valv.atraso e V1/V2 mudam), procurar o vazamento (interno ou no manguito) e repetir a conformidade nos dois manguitos.

## Ensaio com o manguito no membro (perna do usuario, 2026-10-31)

Feito a pedido e com o consentimento do usuario, presente e com a parada local ao
alcance. Sem troca de valvulas: so' as conexoes foram refeitas. Ciclos de 8 s, com
corte do script em setpoint + 15 mmHg. Nada gravado na EEPROM.

Medido na perna: 25-40 mmHg/s ate' 20 mmHg, depois 5-8 ate' 60 e ~11 acima de 60
(bomba a 100%). Pulso arterial de +-1 mmHg na leitura.

- O pulso reprovava o plato (min/max da amostra bruta). Agora min/max usam media
  movel de 1,2 s (`plateau_track_band`). O pico continua bruto.
- O pulso disparava reposicao no vale e, sem valvula aberta, a pressao subia (103 em
  alvo 100 no simulador). Decisoes do plato usam media com tau 0,6 s
  (`hold_mean_mmhg`); P_MAX_ABS continua na leitura bruta.
- O inicio do ensaio fecha os popups do ciclo anterior (`hmi_ui.c`).

Resultado final na perna: NC02 em nenhum dos 5 ciclos.

| SP | inflar (s) | desinflar (s) | residual | NC |
|----|-----------|---------------|----------|----|
| 60 | 9,8 | 2,17 | 7,0 | NC05 |
| 60 | 5,9 | 2,17 | 8,3 | NC05 |
| 80 | 10,1 | 2,88 | 8,6 | NC03 |
| 100 | 12,0 | 3,50 | 8,9 | NC03 |
| 120 | 14,0 | 3,96 | 9,6 | NC03 |

TODO(DECISAO): NC03 e NC05 sao limite fisico neste circuito (bomba a 100% na subida,
V1+V2+V3 abertas na descida): exigem bomba/valvulas de maior vazao ou rever os limites.
TODO(DECISAO): DEFLATING termina em p_segura=10 e o residual e' lido nesse instante, sempre
7-10 mmHg. Correcao: ler depois nao resolve sozinho. Medido nas curvas: <5 mmHg so' 2,7-5,0 s
apos o inicio da descida; o criterio combinado exige mais vazao ou rever os limites.
TODO(SEGURANCA): STABILIZED nao tem limite de tempo no firmware. Se a USB ou o PC cairem
num ensaio remoto, a pressao fica mantida ate' erro, botao ou pedal. Falta um tempo
maximo de plato no firmware antes de uso em pessoa sem operador junto ao equipamento.
TODO(BANCADA): plato a 150 mmHg no membro nao ensaiado; 60 mmHg teve ate' 6 rajadas em 5 s
antes da media lenta, e 80 mmHg ainda teve 5 depois dela (E013 dispara com 7).

### Manguito menor na perna (2026-10-31)

Mesmo firmware, plato de 8 s, um ciclo por setpoint, sem erro do equipamento.

| SP | Inflar (s) | Desinflar (s) | Residual | NC |
|---|---|---|---|---|
| 60 | 5,1 | 2,15 | 9,2 | NC02 (media 58,5, 1o ciclo apos a troca) |
| 60 | 5,3 | 1,73 | 9,4 | NC06 |
| 80 | 6,2 | 1,90 | 9,5 | NC06 |
| 100 | 7,9 | 2,42 | 9,3 | NC05 |
| 120 | 8,9 | 2,76 | 9,3 | NC05 |

Pulso arterial na leitura: +-1,1 a +-2,2 mmHg. Tempo real ate' <5 mmHg: 3,2-4,3 s.
Conclusao: nenhuma melhora vem do controle; subida e descida dependem de bomba e valvulas.
TODO(DIAG): jitter maximo 899 us (186 us logo apos o boot). So' mede o valor maximo: falta
registrar o que rodava no pior caso para achar a origem.

### Fechamento da Fase 7 (2026-10-31)

- Plato: `t_plato_max_ms = 15000` no firmware. Acima dos 10 s da especificacao de proposito:
  sem parada do operador o ciclo desinfla sozinho e registra NC04. Testado so' no host.
- Pilhas: control 256->384, safety e audio 128->192 palavras (main.c e .ioc). Livre em repouso:
  control 215, safety 157, audio 161.
- GET_DIAG (68 bytes): instante e estado do pior jitter e execucao maxima do controle. Em
  repouso: 144 us aos 0,5 s (boot) e execucao de 27 us.
Bancada, manguito menor na perna: sem parada do operador o plato terminou em 15000 ms, NC04, sem erro.
Jitter ficou em 144 us (boot) em 7 ciclos com USB e SD; execucao maxima 38 us. Os 899 us nao se
repetiram e a origem nao foi achada; o GET_DIAG mostra instante e estado se voltarem.
Num ciclo de 80 mmHg a pressao caiu de 81 a 72 em <1 s com bomba e valvulas paradas, provavel
movimento da perna; reentrou em INFLATING e voltou ao plato em ~3 s, sem erro.
Descompressao a 100 mmHg no mesmo manguito variou de 1,48 a 2,79 s entre ciclos, causa nao medida.
TODO(DECISAO): `t_inflar_max_ms` segue em 180 s, placeholder do PID antigo.

### Fase 8: trilha no SD e aplicativo de PC (2026-10-31)

Achados lendo o cartao real: linhas de log e .rec cortadas em 255 bytes (nenhum hash completo),
ID de ensaio repetido apos cada boot (30 de 32 IDs, ate' 56 vezes), corrente reiniciada a cada
boot, curva .csv nunca gravada e sentinela 1e9 no .rec de ciclo sem plato.
Correcoes no firmware: linha de 512 bytes; maior ID relido do index.csv ao montar o cartao; corrente
retomada do ultimo hash gravado; curva a 10 Hz (`T*.csv`); evento `REC` na corrente com SHA-256 do
.rec e do .csv. Confirmado no cartao real: linhas inteiras e elo correto apos reboot. .rec, .csv e
ID novo so' com um ciclo real.
Aplicativo em `pc/` (nivel de usuario). 41 testes com dispositivo virtual, sincronizacao real de 355
ensaios em 25 s (depois 4,6 s) e veredito NAO VERIFICAVEL nos dados antigos.
TODO(BANCADA): um ciclo real pelo aplicativo fecha a aceitacao da Fase 8.
TODO(DECISAO): SHA-256 sem chave detecta alteracao parcial, mas nao quem recalcula o arquivo todo.
Exigir assinatura com chave do equipamento e' decisao regulatoria.
TODO(DECISAO): `seq` do log ainda recomeca no boot; o que garante a ordem e' a corrente.

Ciclos reais pelo app (T00000033-37): .rec completo, curva, IDs em sequencia apos reboot e veredito
INTEGRO; primeiros NC00 reais (insuflacao 3,8 s, descompressao 1,0-1,1 s, residual 3,7-3,9 mmHg).
ABORT_TEST agora tem cancelamento: payload 1 registra NC07 em qualquer fase; vazio segue como fim
normal no plato. Testado no host e no virtual, falta um ciclo real.
Por pedido do usuario, /tests e os logs de eventos e erros foram apagados do cartao com firmware
temporario de uma gravacao (nao ha' comando USB para apagar); o log de auditoria ficou. Copia em
`build/sd_backup_2026-10-31`.

Falso ADULTERADO no app (2026-10-31): FS_READ a partir de offset nao multiplo de 4 devolvia bytes
trocados, sem erro, porque f_read() manda setores direto ao destino e a IDMA do SDMMC so' escreve em
endereco multiplo de 4. O cartao estava certo; a copia local incremental e' que saia errada. A leitura
agora parte de offset alinhado e a retomada da corrente tambem. O app confere o SHA-256 de cada arquivo
que cresce e rebaixa se divergir. Nao foi usado ENABLE_SCRATCH_BUFFER: no codigo gerado, o caminho lento
de escrita espera READ_CPLT_MSG, e as gravacoes da trilha cairiam nele.
Abortar confirmado em ciclo real: T00000002 registrou NC07 com "USB: ensaio cancelado".
TODO(DECISAO): NC00 com plato de 1,1 s: "ate' 10 s" nao tem minimo.

## Fase 9: nivel DEV no app (2026-10-31)

Decisao do usuario: plato sem tempo minimo.
Telas so' apos login (chave em memoria): parametros com JSON e diff, manual com sinal de vida a 10 Hz,
osciloscopio ate' 1 kHz, calibracao e vazamento nos fluxos pedidos (o sistema vai a' pressao e
estabiliza), diagnostico, log de auditoria e atraso da bomba. Rotinas em modo manual, com limite
proprio alem da supervisao do firmware. Falha ou cancelamento nunca vira APROVADO; nao manter a pressao
e' REPROVADO.
Confirmado no equipamento, sem atuar: login, chave errada recusada, 51 parametros, telemetria a 1000
amostras/s sem descarte, diagnostico, autoteste e log de auditoria.
Corrigido: `%f` sai vazio no firmware (nano.specs), entao o log de auditoria perdia antes/depois de
parametro e calibracao, e a mensagem da verificacao na IHM saia sem o erro. `fmt_fixed.h` resolve sem
_printf_float (que traria malloc em tarefas concorrentes).
TODO(BANCADA): manual, vazamento e calibracao pelo app, nao atuados no equipamento real; calibracao
depende do manometro. Medir se a rotina acerta o alvo no manguito pequeno (inercia/redistribuicao).
TODO(BUG): teste de vazamento da IHM segue com o falso APROVADO; o do app substitui.
TODO(DECISAO): histerese da calibracao nao e' avaliada no firmware, so' linearidade.

Rotina de pressao no equipamento real (2026-10-31): manual ok; 60 mmHg com 10 s deu REPROVADO falso
(58,8 -> 46,9), porque a pressao ainda assentava: apos a rajada a leitura cai de 50 a 28 mmHg em 1,5 s e
a queda seguinte desacelera de 2,8 a 0,3 mmHg/s. Com exigencia de assentamento: APROVADO, 58,4 -> 52,7
(0,57 mmHg/s, coerente com o ~0,6 ja' medido), em cerca de 55 s. Depois disso, ainda sem novo ensaio
real: sem rajada dentro da faixa, e faixa avaliada no inicio da janela, para medir vazamento constante.

Vazamento na V3 (2026-10-31, achado pelo usuario): com o rele da V3 (manometro) ligado, queda de
1,1-1,3 mmHg/s; depois de o usuario desligar o rele, 0,16-0,38 mmHg/s a 60 e 100 mmHg. Correcao de
interpretacao: a reta de 1,3 mmHg/s era vazamento real, nao assentamento. Os APROVADOS a 60 e 100 mmHg
valem so' sem a V3. A rajada com ganho medido entrou no mesmo periodo do rele desligado: sua
contribuicao nao foi separada. V1-V3 sao NA (rele ligado = fechada): ramo da V3 a isolar.
TODO(BANCADA): separar sede da V3, saida da valvula e conexoes do manometro. O ~0,6 mmHg/s antes tido
como queda natural pode ser em parte este mesmo vazamento.
Padrao do teste de vazamento pelo app: 100 mmHg, 10 s, 8 mmHg (decisao do usuario).

V3 invertida (2026-10-31): V3 e' NF e V1/V2 NA (usuario); o firmware tratava as tres como NA. Ate' aqui,
em todo ensaio a V3 comandada fechada estava aberta (rele ligado, manometro no circuito) e, comandada
aberta, fechada. Isso explica o vazamento na mangueira do manometro aparecer nos ensaios e "V3 nao
alivia nada" na caracterizacao. Vazamento resolvido pelo usuario (mangueira). Polaridade corrigida com
`inverted_mask`, gravada, ainda sem bancada: TODOS os numeros de ensaio anteriores tinham a V3 assim.
Bancada apos a correcao, 100 mmHg, 10 s, 8 mmHg, mangueira consertada: V3 fechada 98,6 -> 95,3 (0,32
mmHg/s); V3 aberta 99,2 -> 95,5 (0,54 mmHg/s). Ambos APROVADO, cerca de 37 s por ensaio. Falta o usuario
confirmar no ponteiro que a V3 abre e fecha como comandado.
TODO(DECISAO): `handle_deflating` e o estado seguro abrem a V3; com a polaridade certa isso liga o
manometro na descida. Ensaios automaticos e NC00 anteriores rodaram com a V3 invertida: refazer.

V3 em desenvolvimento (decisao do usuario, 2026-10-31): aberta em todo o ensaio, na descida e por 10 s
depois, e 10 s apos sair do manual, para o ponteiro nao travar. Ponteiro confirmado pelo usuario.
TODO(RELEASE): remover `CONTROL_CORE_V3_FOLLOWS_TEST`; no release a V3 abre so' no manual e na calibracao.
Decisao tambem de manter a V3 aberta na descida vale so' ate' esse release.
Manometro: resolucao 2 mmHg, escala 300 mmHg; classe de exatidao nao informada.
Ciclo 80 mmHg: V3 ok (10,00 s apos a descida), mas NC05 (2,38 s) e plato instavel: 80 -> 73,6 em 3,2 s,
reentrada em INFLATING e pulsos de V2 de 30 ms tirando ~7 mmHg. Um ciclo so', montagem nova: repetir antes
de concluir. TODO(BANCADA).

Calibracao real (2026-10-31 21:04): escala 0,94241, offset +5,23 mmHg, 4 pontos, residuo 0,52. Linear na faixa,
mas o circuito vazio passou a ler 5,2 mmHg: autoteste reprova ZERO, residual nao fica abaixo de 5 e a descida
termina mais tarde (100 mmHg: 2,8 -> 3,8 s, dois ciclos). O app agora exige ponto em zero. Coeficientes nao alterados.
Vazao, de ~95 mmHg, tempo ate' 50 e 20 mmHg: V1 0,71/3,04 s; V2 0,73/3,23 s; V3 1,11/4,27 s; V1+V2 0,33/1,46 s;
V1+V2+V3 0,21/0,99 s. A descida ja' abre as tres (telemetria valvulas=7). V3 aliviou sozinha aqui, ao contrario
do teste com V3 aberta a 100 mmHg (0,54 mmHg/s): confirmar como estava a saida da V3 em cada montagem.
Nao trocar V1/V2 por NF: sem energia a pressao ficaria presa; NA alivia. TODO(DECISAO).

Calibracao refeita (21:27): escala 0,97810, offset +0,82 mmHg, 5 pontos, residuo 0,90; autoteste ok, descida 1,0 s.
NC06 (residual 7-8) vem de `p_segura`=10. Com seg.p_segura=4,5 em RAM, 3 ciclos a 100 mmHg, plato 3 s: NC00 nos 3,
descida 2,00/1,68/1,66 s, residual 3,7-3,9. Valor nao gravado. Margem pequena no 1o ciclo (1999 ms) e zero a'
0,5-0,9 mmHg: deriva de zero acima de 4,5 impediria terminar a descida (E004). TODO(DECISAO).

Bateria na perna (usuario confirmou o posicionamento), seg.p_segura=4,5 gravado, calibracao de 21:27:
60 NC02, 80/100/120 NC00; insuflacao 3,1-3,8 s, descida 0,8-0,9 s, residual 2,2-3,4. Bem mais rapido que a
bateria anterior na perna (ins 9-14 s): causa nao medida. Pico no plato passou a usar a media de 1,2 s.
60 mmHg segue NC02 (3 de 3): pico 63,1-67,1 antes do plato.

Rajada na estabilizacao com a potencia do plato e bomba cortada ao abrir a V2: NC02 a 60 mmHg sumiu, pico
60,2-60,8, nenhum pulso de alivio e nenhuma reentrada.
Montagens na perna (usuario): a bateria "perna_final" foi no meio da canela, manguito apertado (ins 3,4 s,
descida 0,8 s); a de referencia e' coxa, manguito mais folgado.
Coxa, 3 x 60, 2 x 80/100/120, plato 8 s, firmware atual: ins 4,6-7,3 s, pico <= 101,3% do alvo, residual 3,6-4,2.
Todos NC05: descida 2,2-3,1 s. Ate' <10 mmHg 1,5-1,9 s; ate' <5 mmHg 2,2-2,7 s; a medida soma os 200 ms de
`t_seguro`. Limite fisico de vazao com esse volume. TODO(DECISAO): valvulas NA maiores ou rever o limite.

## IHM: servico, vazamento, sons e serie de 3 medidas (2026-10-31)

Pedidos do usuario na bancada. `pressure_target.c` traz para o firmware a rotina de ir a' pressao do app.
- Verificacao de calibracao: alvo em mmHg com V3 aberta; bomba para ao assentar; P1 e P2 em sequencia. Antes a
  tela ligava a bomba por % com V1, V2 e V3 abertas. A calibracao completa segue so' no app DEV.
- Vazamento: veredito no firmware. Sai APROVADO/REPROVADO so' com a medida; pedal ou falha = interrompido. O PID
  antigo foi removido. Padrao 100 mmHg, 10 s, 8 mmHg gravado na EEPROM.
- Sons: status do ensaio e encoder independentes. Erro e inicio pelo PC tocam sempre.
- Serie: `measure` vira o ciclo C1 a C3 do registro. So' NC00 conta (usuario); os demais repetem a medida. Na 3a, Refazer
  bateria ou Outro paciente. Pedal com a pergunta aberta refaz a bateria.
Testado no host e no simulador. TODO(BANCADA): tudo isto no equipamento, sobretudo V3 e fim da serie, cuja tela
nao esta' no tour do simulador.

Limite de descompressao: 2 s -> 3,5 s, so' o maximo, decisao do usuario (2026-10-31). Vale para a fase piloto.
O documento-fonte da Trilha ainda diz 1 a 2 s. Ensaios ja' gravados mantem o NC da epoca.

Ajustes: opcao "V3 nos ensaios" (usuario). Ligada e' o padrao; desligada mantem a V3 fechada em todo o ensaio,
inclusive na descida. So' RAM: volta ligada no boot. Sai no release com `CONTROL_CORE_V3_FOLLOWS_TEST`.

Pedido do usuario: V3 desligada por padrao nos ensaios (fechada tambem na descida) e, ao fim da bateria, "Outro
paciente" abre o numero do paciente ja' em edicao, sem a tela de Novo Ensaio, que segue igual no menu.
TODO(BANCADA): sem a V3 a descida conta com V1+V2; repetir a bateria e rever o limite de 3,5 s.

Bateria na coxa com V3 desligada: 8 de 8 NC00. Insuflacao 3,0-5,2 s, descida 0,76-1,95 s, residual 0,8-3,2, pico
<= 102%. Ate' <5 mmHg: 0,56-1,40 s. A previsao de descida mais lenta sem a V3 estava errada: fechar a V3 tira o ramo
do manometro do circuito. Causa nao medida isoladamente. TODO(DECISAO): voltar o limite a 2 s (maior valor 1,95 s) e
avaliar o minimo de 1 s da especificacao, que o firmware nao verifica (ciclo de 0,76 s).

Fim da Fase 9 (2026-10-31): limite de descompressao mantido em 3,5 s por decisao do usuario, que tambem confirmou no
equipamento a verificacao de calibracao, o teste de vazamento, os sons, a serie de 3 medidas e a edicao do paciente.

Falso ADULTERADO no log (2026-10-31): a correcao de alinhamento de 0b755a7 recuava a leitura do fim do arquivo sem
aumentar o alcance, e a corrente retomava da penultima linha em ~3 de 4 reboots. Corrigido com
`StorageFormat_TailReadOffset`. Os elos antigos ficam no log: o app os mostra como "Retomada apos reinicio",
nao verificaveis. Ressalva: esse padrao tambem aparece se a ultima linha for apagada antes de um boot com o firmware
novo; nao ha' como distinguir. A aba Integridade lista cada ocorrencia.

Instalador do app (2026-10-31): `pc/installer/build.py` gera `nPressure-Setup-0.9.0.exe` (46 MB, PyInstaller + Inno
Setup), sem exigir administrador, Windows 10 1809 ou mais novo, 64 bits. Instalar, `--check` com ambiente reduzido e
desinstalar passaram nesta maquina; chave DEV ausente nos 314 arquivos. TODO(BANCADA): testar em Windows limpo
(Sandbox ativado, pendente de reinicio) e com o equipamento. Executavel sem assinatura digital: SmartScreen avisa.

## Bomba e V1 maiores, V2 removida (2026-12-06)

Hardware novo (usuario): bomba de vazao maior, V1 de exaustao maior, V2 retirada; V3 segue para o manometro.
Caracterizacao no manguito grande no copo (`build/bench/bomba_nova_manguito_grande_*`): 0 -> 120 mmHg em 2,7 s a
100%; bomba a 15% ja' sobe ~20 mmHg/s; pulso de 10 ms na V1 tira 13-28 mmHg (8 ms derrubou ~40 mmHg em ciclo).
Com a bomba parada e tudo fechado o circuito perde ~7 mmHg/s a 95, ~2,5 a 70 e quase nada a 10 mmHg (antes
0,3-0,6). Com a bomba girando a poucos %, a perda some: o platô a 100 mmHg se mantem com 1-5% de potencia. Isso
aponta retorno pela bomba parada (sem retencao), nao a V1. Decisao do usuario: calibrar assim mesmo.
Firmware: todo alivio na V1 (regulacao e rotina de ir a' pressao, pulso de 10 ms); manutencao continua
(`manut.continua`, `manut.kp`, `manut.ki`, ids 0x0410-0x0412): perto do alvo a bomba fica num PI de pressao, V1 so'
com excesso >= `valv.grossa`; E013 quando a bomba satura abaixo da banda por `vaz.janela`. Pico fora do platô pela
pressao do PI (0,15 s): cada curso do embolo salta ~5 mmHg na tubulacao junto do sensor. P_MAX_ABS segue bruto.
Gravado na EEPROM: valv.grossa=15, valv.pulso_min=8 (padroes de manut.* = 1 / 0,02 / 0,02).
Bateria 60/80/100/120/150 x2, plato 8 s: 10 de 10 NC00, insuflacao 1,1-2,8 s, desinsuflacao 0,68-1,35 s,
residual 2,1-3,1 mmHg, nenhum pulso de V1.
GET_STATUS ganha operador, participante e medida (22 bytes; o app aceita os 17 antigos). IHM: resultado mostra a
desinsuflacao primeiro, em decimos de segundo. App: le a configuracao do equipamento ao conectar, painel "Ultimo
ensaio" na barra lateral e colunas de desinsuflacao/insuflacao na tabela de ensaios.
TODO(DECISAO): o teste de vazamento mede com a bomba parada e vai reprovar sempre com este circuito (~5 mmHg/s a
100 mmHg). A rotina de ir a' pressao (verificacao de calibracao, calibracao do app) levou 81 s e terminou em 92 com
alvo 100: precisa segurar a pressao com a bomba, como o plato. Nao alterada.
TODO(BANCADA): manguito pequeno e membro com a bomba nova; calibracao do sensor nao foi refeita (nao depende da
bomba).
Perna do usuario (2026-12-06), mesmo firmware, plato 6 s: 60/80/100/120 mmHg, 4 de 4 NC00; insuflacao 0,7-2,1 s,
desinsuflacao 0,54-1,00 s, residual 1,8-3,2 mmHg, pico <= 104,5% (60 mmHg) e <= 102,5% nos demais, nenhum pulso de V1.
A 60 mmHg houve uma saida do plato nos primeiros 2 s (bruto 53-68 com pulso e cursos do embolo; media 60 +-0,5).

### Apagar os ensaios do cartao (2026-12-06)

Pedido do usuario: limpar os ensaios de bancada antes do uso clinico. Comando `TESTS_ERASE` (0x0170, so' DEV,
acrescimo ao Apendice A), payload ASCII `APAGAR` como trava; so' com o equipamento parado. Apaga `/tests` inteiro
(registros, curvas e index.csv); `/logs` fica, e o log de auditoria grava "ensaios apagados (DEV): N arquivos,
ultimo Txxxxxxxx". O maior ID vai para `/tests/base_id.txt`, lido junto com o index.csv no boot: a numeracao continua
sem reutilizar IDs. As linhas REC do log de eventos dos ensaios apagados continuam la' (a verificacao do app so'
percorre o indice, entao nao acusa falta). App: botao "Apagar ensaios" na aba Diagnostico com confirmacao dupla
(aviso e digitar APAGAR); depois apaga a copia local daquele numero de serie e sincroniza de novo.
Testes: host (USER recusado, trava errada/curta recusada, resposta de 9 bytes) e GUI com o simulador.
TODO(BANCADA): executar no equipamento real (apaga os ensaios de bancada do cartao).

### Proximo paciente automatico e sessao lembrada (2026-12-06)

Pedido do usuario: nao reconfigurar a cada paciente nem a cada vez que liga. Ao fechar a 3a medida valida o
paciente avanca sozinho (P005 -> P006, medida 1); o popup diz "P005 concluido. Proximo: P006" e oferece
"Refazer P005" (volta ao paciente e recomeca as 3) ou OK; fecha sozinho em 8 s, e o pedal ja' comeca o proximo.
Substitui "Refazer bateria / Outro paciente" e a regra antiga "pedal com a pergunta aberta refaz a bateria".
Operador, paciente e medida da serie vao para a EEPROM (registro A/B de 20 B em 0x0A80/0x0AC0, magic "SESS",
seq e CRC32), gravados so' quando mudam (~3 paginas por paciente) e restaurados ao fim da tela de boot.
Medida fora de 1..3 no registro recomeca a serie; sem registro valido fica 0/0 como antes.
Testes: host `test_ui_series` (avanco, refazer uma vez so', refazer some ao iniciar o proximo, sobrevive ao
desligar, sem gravacao repetida). Simulador de PC compila.
Risco conhecido (ja' existia): a EEPROM nao tem mutex; uiTask (sessao, Ajustes), usbProto (PARAM_COMMIT) e
calibracao gravam por tarefas diferentes. Todas so' com o equipamento parado e por acao humana.
TODO(BANCADA): desligar e ligar no meio de um paciente e conferir operador/paciente/medida.

### Sensor MPXV5100GP (ate' 300 mmHg) e troca de sensor no boot (2026-12-06)

O usuario montou o MPXV5100GP. A escolha continua na compilacao (`pressure_sensor_model.h`), agora com presets
proprios: `cmake --preset Debug-5100` / `cmake --build --preset Debug-5100` (saida `build/Debug-5100/`); `Debug` e
`Release` ficam fixos no MPXV7025DP. A versao do firmware leva o sensor ("0.6.0-5100" / "0.6.0-7025"): vai no HELLO
e em cada registro de ensaio. O app abre a faixa do alvo ate' 300 quando a versao termina em "-5100" (o firmware
recusa acima do limite de qualquer jeito).
Troca no boot (`Core/App/Cal_Port/Src/sensor_change.c`): a EEPROM guarda o modelo com que calibracao e limites
foram feitos (0x0B00, magic "SSNR", CRC32). Modelo diferente do compilado -> calibracao volta a' de fabrica,
seg.p_max_abs / limite.setpoint_max / limite.setpoint_alerta voltam ao padrao do sensor novo (ordem que respeita
setpoint_max < p_max_abs), tudo gravado, e o log de auditoria registra "SENS Sensor trocado: A -> B" quando o SD
monta. Sem registro do modelo e com dados gravados, o anterior e' o MPXV7025DP (unico ate' aqui). O modelo novo
so' e' gravado se parametros e calibracao gravaram; falhando, repete no proximo boot e o log diz FALHA.
Testes: host `test_sensor_change` nos dois sensores (troca, mesmo sensor, EEPROM nova, sem registro).
TODO(BANCADA): calibrar o MPXV5100GP com o manometro (o de fabrica so' usa a curva nominal; offset do datasheet
0,088-0,313 V), conferir E001 a 320, ensaios em 200/250/300 mmHg no manguito grande (bomba, V1, tempos), e o
sensor no membro so' depois disso.

### Calibracao com a bomba segurando e V3 esvaziando sempre (2026-12-06)

Ponto de calibracao com a bomba nova: a rotina antiga (rajadas e bomba parada) perde ~5 mmHg/s pelo retorno da
bomba. App 0.9.2: `procedures.go_and_hold` sobe a 100% e segura com PI na bomba (2 %/mmHg, 2 %/(mmHg.s), filtro
0,15 s, mesmo do plato do firmware) ate' `Holder.stop()`; a aba Calibracao usa isso, e a captura tenta de novo
ate' 8x (1 s) quando o firmware responde "ainda variando" (desvio > 1 mmHg). Limite dos pontos pelo sensor:
170 (7025) ou 290 (5100, E001 em 320). Bancada, MPXV5100GP, manguito grande no copo, V3 + manometro:
100/150/200/250/290 mmHg prontos em 7,6-21 s, media a +-0,1 do alvo, bomba 2-7%, ondulacao do embolo -3/+5 mmHg,
captura aceita (desvio 0,48-0,95; 150 na 2a tentativa).
Bug achado pelo usuario: com a V3 sem acompanhar o ensaio (padrao), o IDLE fechava a V3 na hora e ignorava os
10 s de esvaziamento armados ao sair do manual/calibracao/servico: o manometro ficava preso na ultima pressao.
Agora o esvaziamento vale nos dois modos (control_loop.c).
Primeira gravacao do firmware 5100 desta sessao foi parar na placa de outro projeto que estava no ST-Link
(usuario avisou); conferir o "Device name" antes de gravar.
Calibracao do MPXV5100GP pelo usuario (app 0.9.2, manguito no copo, pontos 0-290): REPROVADA por linearidade
(motivo 6, residuo 2,23 mmHg > cal.linearidade_max 2,0). Nada gravado: segue a calibracao de fabrica (curva nominal).
Usuario: acima de 150 mmHg o manometro fica ~5 mmHg abaixo do valor do equipamento; decisao do usuario: deixar
assim por ora. TODO(DECISAO): recalibrar (outro manometro ou cal.linearidade_max) antes do uso clinico acima de 150.
