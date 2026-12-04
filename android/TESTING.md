# Android audio regression

Run **Android - emulator audio regression** manually in GitHub Actions on the
branch containing this workflow. GitHub only exposes manual dispatch after the
workflow exists on the default branch. Until then, an empty commit containing
`[run android tests]` on `codex/fix-user-refresh` runs this workflow. Other pushes
skip its job. It does not publish an installer. It compiles an x86_64 test APK; production ABI defaults
remain ARM. Test dependencies are confined to the instrumentation APK.

The suite exercises the actual native renderer offline for SF2, DX7, Analog and
Hammond: audible Note On, Note Off, pedal hold/release, SF2 preset loading, and
128 input notes routed to each of six layers while gains move. A separate smoke
test launches the app and captures the mixer. It does not yet navigate every
editor or automate the document picker.

Download **Android-emulator-audio-report**, including on failed runs:

- JUnit/HTML results identify failing assertions.
- `audio-regression/*.wav` contains the rendered note/release and stress audio.
- JSON includes RMS levels, SF2 load time, render mean/max, full-scale sample
  counts and adjacent-sample jumps. Jump/clipping metrics are observations, not
  automatic proof of clicks or DSP overload.
- `mixer.png` and `logcat.txt` help diagnose launch/layout/native crashes.

The SF2 fixtures are small original generated sine samples, including a paired
SoundFont 2.04 `sm24` precision test; they are not representative large piano
banks. DX7 uses the existing bundled bank. A failure in pedal release
is expected until the identified routed-note bookkeeping defect is fixed; do not
weaken the assertion to make the report green. The suite establishes a baseline
without changing synthesis, sustain or polyphony settings in the shipping app.

128 input notes is a stress scenario, **not proof of 128 simultaneous surviving
voices**. Region layering, voice stealing and per-engine release characteristics
need voice-count instrumentation and additional tests. No emulator timing is a
pass/fail promise for the Samsung tablet, and offline PCM does not measure
AudioTrack underruns or USB routing.

With a local Android SDK/JDK 17/Gradle 8.9 and running emulator:

```sh
gradle -p android -PtestAbis=x86_64 :app:connectedDebugAndroidTest
```

On a physical ARM tablet, omit `-PtestAbis=x86_64`. Required follow-up hardware
checks: large user SF2 import without UI/audio stalls, AudioTrack underruns and
render deadline measurements, USB reconnect/actual routed device, sustain,
six-layer chords and fader movement. Keep 128 voices per layer as the requirement.

## Trim, teto, Rhodes e recuperação automática

Teste local de DSP, sem SDK/JDK (C++17 e `clang++`, ou `CXX` equivalente):

```sh
android/tests/run-host-dsp.sh
```

O executável é gerado no diretório temporário do sistema. Ele compila o mixer
real com um cabeçalho JNI apenas para o teste de host, sem abrir saída Android.
Valida o trim final +6 dB, identidade bit a bit do limitador abaixo do teto,
picos ≤ −0,3 dBFS, ganho estéreo ligado e release. Também exercita o Rhodes no
mixer, roteamento MIDI/canais/pedal, pitch bend, panic, 64 vozes e ausência de
alocação em Note On/Off/CC/render. Não substitui o build NDK/Oboe do CI.

Novas regressões instrumentadas:

- `MidiLearnRegressionTest.velocityPrefixNeverConsumesAnyActiveLearnOrTouchesTheHud`:
  CC88 em todos os valores com aprendizados de layer, geral, pad e transpose
  ativos; não consome learn, não toca o HUD e não enfileira controles de áudio.
- `previousAndNextHaveIndependentPersistentLearnTargets`: separação das setas.
- `AudioRegressionTest.electricPianoPedalRoutingAndEffectsUseTheRealMixer`:
  JNI/mixer Rhodes, canal filtrado, sustain, pan e envio de reverb.
- `cancelledSampleDecodeCannotReplaceANewerMotor`: NPNO obsoleto preserva o motor
  escolhido depois dele.

Na validação física/CI, conferir também:

1. Início frio repetido em 128/256/512 frames, Oboe e AudioTrack; gravar
   `adb logcat -s ClassicAudio`. Conferir até três tentativas, buffer/burst e
   ausência de reabertura de estabilização quando a latência já é adequada.
2. Reiniciar áudio manualmente; retirar/reconectar fone/USB, provocar desconexão
   AAudio e voltar do segundo plano. Conferir áudio recuperado, seleção de saída,
   nenhum stream duplicado e nenhuma nota presa. Injetar falha de start/callback
   em dispositivo de teste e conferir que as tentativas terminam.
3. Casio enviando CC88 seguido de Note On, com cada tipo de learn ativo;
   somente outro CC deve ser aprendido e a nota deve soar normalmente.
4. Comparar Rhodes e NPNO “EP1 Deep” com MIDI/ganhos iguais ao desktop; ouvir os
   sete presets, wheel Depth, canais, pedal e pitch bend. Medir pico do mix com
   múltiplas layers e EQ/ganhos elevados, além da CPU em ARM de 32 e 64 bits.
5. Percorrer as setas de todos os motores, inclusive wrap e MIDI mantido em
   valor alto (um passo por pressão). Alternar rapidamente NPNO/NSMP enquanto
   outras layers tocam: apenas o último pedido deve aparecer após a carga.
6. Salvar/reabrir Live Set, exportar/importar preset Rhodes e restaurar backup
   Android; comparar todos os controles, profundidade via CC1 e learn das setas.
   Abrir programas anteriores e confirmar os parâmetros antigos preservados.
7. Inspecionar os cartões em tablet/telefone e inspector aberto: setas e PAN
   acessíveis, arraste do knob e duplo toque centralizando, sem interferir no
   fader. Pads vazios devem abrir seletor; carregados devem tocar com filtro de
   canal MIDI diferente, desde que a layer não esteja silenciada/desligada.

Sem SDK/JDK local, o APK, a instrumentação, screenshots e as rotas físicas não
foram executados nesta alteração. A revisão de delimitadores Java não equivale
à compilação Java/Android.

### Regressão Android 2

Sem SDK, executar na raiz:

```sh
bash android/tests/run-host-dsp.sh
bash android/tests/run-host-dsp.sh --sanitize
```

A suíte confere a ABI Java/C++ dos 49 parâmetros Rhodes (nomes, limites, padrões,
passos), bypass exato do painel neutro, efeitos ativos sem NaN/Inf/alocação,
CC1 alterando somente rate, pedal/panic, preservação do send de reverb ao recarregar,
blocos de 1/255/256/257/1025 frames e trims do Hammond, além das regressões anteriores.
O segundo comando usa AddressSanitizer e UndefinedBehaviorSanitizer.

No CI/emulador, executar também `MidiLearnRegressionTest`, incluindo reatribuição
mute → seta → mute e independência de canais. Em tablet, verificar rolagem de todas
as seções Rhodes, foto/crédito, persistência de cada seção em Live Set/preset/backup,
CC1 com o editor aberto, e voltar a um programa antigo sem ligar Vari-Pan novo.
Comparar Leslie SLOW/FAST em fones e volume entre registros. Testar reverb antes e
depois de trocar/recarregar o motor. Sem SDK/JRE local, essas verificações de UI,
compilação Java/NDK e instrumentação permanecem pendentes.

Regressões Android 3: a suíte host verifica RATE padrão zero, bypass exato do
Vari-Pan em RATE zero com/sem Sync, efeito audível com RATE positivo, CC1 de
0 a 12 Hz sem alterar depth e percussão OFF/click ≤10% em todos os registros
Hammond (preservando click menor). No dispositivo, conferir os sete presets
Rhodes com RATE zero, knob até zero e programas antigos com RATE/click/percussão
customizados preservados após salvar/carregar e backup. Os testes instrumentados
existentes não contêm expectativas dos defaults antigos que precisem de ajuste.
