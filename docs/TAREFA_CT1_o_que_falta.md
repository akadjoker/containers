# CT1: o que faltou a ct nos programas sem std

Encontrado em 2026-12-04, ao portar o Assistente do animator para o `zen_assistant` (tarefa A1, sem std) e ao escrever
as ferramentas `ui_*` do animator (J13). Cada ponto diz quem tropecou e o que fez para seguir. Quando se fizer um ponto,
risca-se aqui e o programa troca o seu remendo pela ct.

## Faltas

1. **Sistema de ficheiros.** Nao ha pastas (criar, listar, apagar), rename que substitui, tamanho de ficheiro, caminho
   canonico nem a pasta temporaria. O `zen_assistant` escreveu `assistant::fs` (`src/assistant/util/Fs.{h,cpp}`) sobre
   POSIX e Win32. Pedido: um `ct/fs.hpp` com isso, caminhos em UTF-8 tambem no Windows.
2. **`ct::FileStream` no Windows abre com `std::fopen(p.c_str())`**: os caminhos sao ANSI, nao UTF-8. O `zen_assistant`
   nao o usa e abre com `_wfopen`. Pedido: `_wfopen` com o caminho convertido de UTF-8.
3. **`ct::Json::dump` com UTF-8 invalido** escreve os bytes como vem; os servidores (Anthropic, OpenAI) recusam esses
   corpos. O nlohmann trocava-os por U+FFFD. O `zen_assistant` limpa o texto antes (`assistant::dump`). Pedido: uma opcao
   do `dump` que substitui por U+FFFD (ligado a SUSPEITAS, «Json aceita bytes que nao sao UTF-8»).
4. **`ct::Json`: comodidades.** Nao ha `value(chave, defeito)` nem listas com chavetas para objectos e arrays. O
   `zen_assistant` fez `jobject`, `jarray`, `jstr/jbool/jint`. Fica registado tambem, como diferenca do nlohmann e nao como
   erro: as chaves ficam pela ordem de insercao (o nlohmann ordenava) e numa chave repetida ganha a primeira (no nlohmann,
   a ultima).
5. **`ct::Rc` tem a contagem nao atomica** e nao pode passar entre threads. Pedido: um `Arc` (contagem atomica), ou
   escrever no cabecalho que o `Rc` e so de uma thread.
6. **Os cabecalhos da ct puxam std:** `detail/utils.hpp` inclui `<iterator>`, `<type_traits>`, `<limits>` e `<new>`, e usa
   `std::memcpy` e `std::is_integral`. O codigo dos programas fica sem std, mas a compilacao continua a ler esses
   cabecalhos. Decidir se fica assim (sao cabecalhos sem codigo) ou se se trocam.
7. **Avisos do GCC 13 nos cabecalhos:** `string.hpp:997` `-Wmaybe-uninitialized` ao copiar um `Json` (aparece no
   `zen_assistant` e no animator, tambem no MinGW), e `-Warray-bounds` em `ct::String::assign(const char*)` com um literal
   maior que o buffer SSO (`zen_assistant`, `AnthropicProvider.cpp`). Parecem falsos positivos; ver se se calam sem
   esconder nada.
8. **`ct::String` sem minusculas nem comparacao sem caixa.** A J13 escreveu `lowered` (`src/ui/UiWindow.cpp`) e
   `lowerTrimmed` (`src/mcp/UiDriver.cpp`) no animator. Pedido: `to_lower`/`to_upper` ASCII e `equals_ignore_case`.
9. **`ct::HttpServer` responde de forma sincrona e envia a resposta so no `poll` seguinte.** A J13 do animator teve de
   correr frames da janela dentro do handler e de esperar 250 ms antes de desligar o servidor (um pedido que chegue
   nesses 250 ms e o caso conhecido por resolver). Pedido: uma resposta adiada (o handler guarda o pedido e responde
   depois) e o envio no mesmo `poll`.

## Falhas encontradas

## Onde ficou
