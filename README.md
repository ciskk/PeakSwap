<p align="center">
  <img src="assets/peakswap-icon.png" width="128" alt="PeakSwap" />
</p>

<h1 align="center">PeakSwap</h1>

<p align="center">
  Utilitário leve em <strong>C++20 nativo</strong> para Windows 10/11 que une <strong>troca rápida de saída de áudio em 1 clique</strong> e um <strong>Abafador de Tiros em tempo real</strong> para jogos de tiro (PUBG, CS2, Warzone, etc.).
</p>

<p align="center">
  <img src="https://img.shields.io/badge/Windows-10%20%2F%2011%20x64-0078D4?style=flat-square" alt="Windows 10/11" />
  <img src="https://img.shields.io/badge/C%2B%2B-20%20Nativo-00599C?style=flat-square" alt="C++20" />
  <img src="https://img.shields.io/badge/Lat%C3%AAncia-~1.5%20ms-10B981?style=flat-square" alt="Latência ~1.5 ms" />
  <img src="https://img.shields.io/badge/Licen%C3%A7a-MIT-22D3EE?style=flat-square" alt="MIT License" />
</p>

---

## Recursos

- **Troca Instantânea de Saída (`⇄`)**: Clique com o botão esquerdo no ícone da bandeja (ou pressione `Ctrl+Alt+S`) para alternar entre suas saídas favoritas (ex.: Headset ↔ Caixa de Som) via Windows Core Audio (`IPolicyConfig`), carregando automaticamente o perfil salvo de cada dispositivo.
- **Abafador de Tiros por Altura (`PeakLimiter`)**: Limiter *brickwall* com *lookahead* de **1,5 ms** e *stereo/multi-channel linking*. Segura picos violentos de tiros e explosões sem reduzir passos nem distorcer a direção 3D do áudio.
- **Realce de Passos + Equalizador de 3 Bandas**: Pré-ganho suave (`0` a `+12 dB`) e controles diretos de **Graves**, **Médios** e **Agudos** de `-12 dB` a `+12 dB`.
- **Interface Minimalista com GDI+ (`SettingsWindow`)**: Ao abrir as configurações, exibe uma janela limpa e anti-serrilhada em duas colunas: seleção rápida de **Saída de Áudio** (com favoritos `★`), seletor de **Aplicativo**, medidor ao vivo com **Limite de Tiros** e **Realce de Passos**, e **Equalizador** de 3 bandas.
- **Volume Dinâmico por Contexto + Filtro por Janela**: Com **Todas as janelas** selecionado, o controle principal exibe **Volume Geral** do dispositivo; ao clicar em um aplicativo aberto, o controle muda automaticamente para **Volume da Janela** (com suporte a apps multi-processo) e permite escolher entre **Só em foco** ou **Sempre aberto**.
- **Ativação e Restauração em 1 Clique**: Instala o filtro oficial do Windows apenas no dispositivo escolhido, salva backup automático do registro e permite restaurar o áudio original em 1 clique.

---

## Arquitetura

| Componente | Função |
| :--- | :--- |
| **`PeakSwap.exe`** | Aplicativo da bandeja do sistema (Win32 + GDI+), troca rápida de saídas, atalhos globais, monitoramento de janela alvo e janela de Configurações Avançadas. |
| **`PeakSwap.APO.dll`** | Audio Processing Object (EFX) nativo carregado dentro do `audiodg.exe`, sem dependências externas, comunicando via memória compartilhada *lock-free* ([SharedState.h](src/shared/SharedState.h)). |
| **`PeakSwap.Installer.exe`** | Ativador com elevação UAC sob demanda, backup imutável de `FxProperties` em `C:\ProgramData\PeakSwap\backups` e reinício seguro do `Audiosrv`. |
| **`peakswap_dsp`** | Biblioteca estática C++20 livre de alocações no thread de áudio (`BiquadFilter`, `PeakLimiter`, `AudioPipeline`). |

---

## Como Compilar e Testar

Pré-requisitos no Windows 10/11: Visual Studio 2022/2026 com ferramentas C++ (MSVC x64), CMake e Ninja.

```powershell
.\build.ps1
```

O script compila todos os alvos em **Release x64** dentro de `build/` e executa automaticamente:
1. `peakswap_dsp_tests.exe` — valida transparência de passos, trava de disparos, preservação estéreo 3D, EQ de 3 bandas, segurança contra `NaN`/`Inf` e gera WAVs comparativos em `build\test_output\`.
2. `peakswap_apo_tests.exe` — valida carga COM de `PeakSwap.APO.dll`, negociação de formato, latência de `1,5 ms`, `APOProcess`, IPC em tempo real e `DllCanUnloadNow() == S_OK`.
3. `PeakSwap.Installer.exe --self-test` — valida serialização de backup e inspeção somente leitura dos endpoints ativos.

---

## Como Ativar no seu Headset

1. Execute `.\build\PeakSwap.exe`.
2. Selecione seu fone de ouvido (clique esquerdo no ícone da bandeja ou pelo menu do botão direito).
3. Abra **Configurações Avançadas...** e clique em **Ativar motor** no topo (ou **Instalar motor de áudio (Admin)** no rodapé) e aceite o prompt UAC.
4. Ajuste **Limite de Tiros** e **Realce de Passos** ouvindo o efeito ao vivo sem atraso.
5. Para desfazer tudo a qualquer momento, clique em **Remover motor**.

---

## Licença

Distribuído sob a licença [MIT](LICENSE).
