# Classic Player Android

Base inicial do aplicativo Android, separada do projeto desktop. O mínimo é **Android 6.0 / API 23**; a primeira validação é pensada para tablet em orientação horizontal, incluindo o Galaxy Tab A7.

## O que já existe

- Tela Live Set responsiva em paisagem, com oito posições por banco.
- Navegação visual entre Live Set e Mixer, abrindo inicialmente no Mixer com seis layers e faders maiores.
- Descoberta de dispositivos MIDI USB usando a API MIDI nativa do Android 6.
- Tela cheia e tela mantida ligada durante o uso.

O áudio é renderizado por um motor SoundFont nativo (`TinySoundFont`) dentro do APK. Cada uma das seis layers pode carregar um arquivo `.sf2`; o arquivo é copiado para o armazenamento privado do aplicativo e continua disponível offline. As notas MIDI USB, sustain (CC64), All Notes Off (CC120/123), volumes individuais e master são enviados ao mesmo motor.

As layers também aceitam bancos Yamaha DX7 SysEx de 32 vozes (`.syx`) usando o mesmo núcleo FM MSFA/Dexed do desktop, além do motor nativo Classic Keys Analog com presets de fábrica. O editor da layer lista os presets reais do SF2 ou os 32 timbres do banco DX7.

## Abrir e testar

1. Instale Android Studio com JDK 17 e Android SDK Platform 35.
2. Abra a pasta `android` como projeto no Android Studio e permita a sincronização do Gradle.
3. Conecte o tablet por USB, habilite a depuração USB e execute o módulo `app`.

O APK será instalado em Android 6 ou superior. Para MIDI USB, use um adaptador OTG quando o dispositivo exigir.

## Latência de áudio

A partir da versão 1.0.3, a saída tenta usar um callback nativo Oboe/AAudio com baixa latência e modo exclusivo. Quando o dispositivo não oferece essa rota, o app mantém a saída compatível via AudioTrack. O tamanho escolhido (por exemplo, 128 frames) é um pedido: o Android ou a interface USB podem conceder um buffer maior. A tela Áudio/MIDI mostra o buffer e o burst efetivos, o modo de saída, underruns e a latência estimada somente da saída (sem incluir o percurso MIDI). Uma meta de 5 ms de tecla a som exige medição física no conjunto tablet, CK61 e cabo; não é garantida pela configuração de 128 frames.

O Oboe 1.9.3 é obtido da fonte oficial durante a compilação, com verificação SHA-256. Sua licença Apache 2.0 está incluída em `app/src/main/assets/licenses/Oboe-LICENSE.txt`.

## Limitações atuais

- Os motores SF2, NPNO, NSMP, DX7, Analog, Hammond, Rhodes e os pads têm renderização real; a saída física separada por layer ainda não está disponível.
- Latência, rotas USB e carga máxima dependem do dispositivo e precisam de validação em hardware.
`LicenseManager` já mantém token, nome/e-mail da conta e uma janela offline de 30 dias; a tela de login e a validação HTTP serão conectadas ao serviço na próxima integração.
 A tela de login Android foi adicionada e envia as credenciais para `/v1/auth/login`; após sucesso, o Mixer é aberto e a sessão fica disponível offline.
 Ao voltar para o app, a sessão é validada em `/v1/license/validate`; falhas de rede preservam o modo offline, enquanto uma rejeição explícita exige novo login.

## Correções de áudio e Classic Rhodes

O mix dos motores SF2/NPNO/NSMP/DX7/Analog/Hammond/Rhodes recebe o mesmo trim
final de **+6 dB** do desktop. Os ganhos, os faders e os valores dos programas
continuam na escala anterior; o TSF permanece em −6 dB e a calibração Hammond em
3,25. O novo teto estéreo é −0,3 dBFS, com ataque por pico do bloco e release de
65 ms. Abaixo do teto, sem redução anterior, o processamento é identidade exata;
não há saturação suave nem atraso adicional. Após sobrecarga, o ganho retorna
progressivamente. Grandes stacks podem, portanto, acionar a proteção.

CC88 (prefixo de velocity MIDI 1.0) é descartado antes do HUD, de qualquer MIDI
Learn, mapeamento ou encaminhamento ao motor. O parser continua consumindo os
bytes normalmente, inclusive running status; as notas seguintes são preservadas.

A abertura Oboe mantém a negociação Exclusive → Shared e repete a abertura até
três vezes, com pausas de 120 ms, quando falha ou recebe uma rota sem LowLatency
ou buffer excessivo. Um burst físico maior que o buffer solicitado é respeitado.
Depois do limite, uma rota funcional de compatibilidade é mantida. Logs
`ClassicAudio` registram tentativa, dispositivo, pedido, buffer, burst e modo.
Um monitor fora do callback detecta erro assíncrono e ausência de callbacks por
750 ms (com carência inicial de 1 s). AudioTrack também monitora falhas, ausência
de escrita e configurações rebaixadas. As recuperações têm até três tentativas,
sem manter dois streams simultâneos; notas pendentes são desligadas na reabertura.

Conectar/remover saída de fone/USB ou voltar do segundo plano solicita reabertura
com debounce. A enumeração inicial de dispositivos não conta como troca de rota.
A seleção USB explícita é preservada: quando ela some, pode ficar indisponível
até reconectar, quando seu novo ID é resolvido pelo nome/tipo. Seleção automática
e fones removidos retornam à saída do sistema. Após o primeiro áudio estável,
há uma única avaliação em aproximadamente 1 s: só ocorre a reabertura adicional
se o buffer exceder o pedido arredondado mais um burst, ou a latência medida
exceder (pedido arredondado + dois bursts) / taxa + 8 ms. A avaliação AudioTrack
usa o buffer efetivo como estimativa. O botão **reiniciar áudio** permanece.
O layout da tela de áudio não mudou. Os limiares precisam de validação física.

**Classic Rhodes** aparece na seleção de motor da layer. É o motor próprio em
C++17, sem JUCE, com até 64 vozes (respeitando o orçamento compartilhado), sete
presets — Clássico, Suitcase, Brilhante, Suave, Bark, Vari-Pan, Estúdio — e knobs
Volume, Release, Timbre, Bark, Rate (0,5–12 Hz) e Depth. CC1 controla Depth quando
MOD está habilitado; sustain, pitch bend de ±2 semitons e CC7/11/120/121/123 são
tratados por canal. Vari-Pan usa ganhos opostos nos canais, sem Leslie. A
calibração pré-efeitos é a mesma do desktop (`ep::outputCalibration = .12f`).
A construção e o ajuste do EQ do modelo ocorrem no worker, antes da publicação.
O áudio usa armazenamento fixo e os mesmos efeitos, pan e ganho da layer.

Os seis controles e o preset Rhodes são persistidos nas preferências, Live Sets
e exportação/importação de presets da layer. O backup automático Android inclui
as preferências do motor; ele não depende de arquivos externos para o Rhodes.
Os campos são aditivos, mantendo a leitura dos programas antigos e a versão do
aplicativo. A roda CC1 também atualiza a profundidade persistida.

As setas **◀ ▶** nos cartões percorrem circularmente os timbres do motor atual:
SF2 no arquivo, DX7 no banco, Analog/Hammond/Rhodes nos presets e NPNO/NSMP na
biblioteca da categoria. Long-press em cada seta abre seu próprio MIDI Learn
(CC + canal); o acionamento é por transição de valor abaixo de 64 para ≥64.
Os dois mapeamentos também acompanham programas e presets exportados.
NPNO/NSMP exibem “Carregando…” e decodificam no worker; uma nova escolha substitui
as pendentes. Uma decodificação já iniciada pode terminar, mas seu resultado é
descartado se houver pedido mais novo, sem publicar o instrumento antigo.
NSMP agora permite categorizar os arquivos importados e os já existentes.
Piano Elétrico, Piano DX e Órgão recebem Release zero ao carregar NPNO/NSMP/SF2;
Rhodes nasce com Release zero. Programas salvos mantêm os ajustes explícitos.

O cartão da layer agora tem knob de PAN: arraste verticalmente e use duplo toque
para centralizar. SF2 mantém ganho unitário no centro; fontes mono mantêm −3 dB,
e o Rhodes conserva seu estéreo Vari-Pan com centro unitário como no desktop.
Pads carregados são acionados por toque sem filtro de canal MIDI; pads vazios
abrem o seletor. Uma layer OFF/MUTE/SOLO pode silenciar o áudio por definição.

Não há saída física separada por layer nesta alteração. Isso exige ampliar o
`UsbDirectAudio`/renderizador estéreo para N canais, negociar os canais e formatos
reais do dispositivo USB e oferecer atribuição de pares por layer, incluindo
persistência, fallback e testes em interfaces multicanais. Estimativa inicial:
5–10 dias de desenvolvimento e 2–3 dias de validação em hardware, sujeita aos
descritores e formatos aceitos pelas interfaces.

### Atualização Android 2 (desktop até 53cbe79)

Classic Rhodes mantém os seis controles legados e acrescenta os 49 parâmetros do
painel desktop, em seções de até três knobs por linha, no painel com rolagem.
Mech/Pedal Noise, voicing, compressor, chorus, phaser, delay, Vari-Pan e Amp/Cab/Mic
são processados pelo DSP importado. Sync usa 120 BPM (não há relógio de host no app).
CC1 altera a taxa do Vari-Pan (0–12 Hz); não altera sua profundidade.
Novas layers e seleção de presets de fábrica deixam Vari-Pan habilitado com RATE
em zero: efeito desligado até aumentar RATE pelo knob ou CC1, mesmo com Sync. Programas antigos
sem os campos novos mantêm o painel neutro e o tremolo legado. Os 55 valores são
salvos no Live Set, preset exportado e preferências incluídas no backup.
O trim importado é compensado antes do mix Android, que já aplica +6 dB.

A foto da layer Rhodes é “Rhodes Mark III”, Fetz / Wikimedia Commons, domínio
público; recortada, redimensionada e clareada no desktop.
Fonte: https://commons.wikimedia.org/wiki/File:Rhodes_Mark_III.jpg
O crédito também aparece no editor da layer.

O Hammond legado recebe o Leslie com pan oposto entre drum e horn e o nivelamento
dos 33 registros compartilhados. Continua usando apenas o reverb da layer.
A troca para Classic B3, seus controles finos e seu novo catálogo não foi portada;
veja `../RELATORIO-ANDROID2.md` para a avaliação das dependências JUCE.
Aprender uma seta substitui o controle anterior da mesma layer no mesmo CC/canal,
e aprender um controle substitui a seta anterior. Canais diferentes são preservados.

Ao selecionar qualquer registro Hammond, a percussão vem OFF e KEY CLICK fica
no máximo em 10%; layers novas começam em 10%. Valores salvos de percussão e
click continuam carregando sem limitar os ajustes do usuário.
