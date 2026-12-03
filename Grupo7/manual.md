# Manual do Jogador — Cofre Cromático (Módulo 7)

## Objetivo

Desbloquear o **Cofre Cromático** apresentando os **4 cartões de cores** na ordem correta exigida pela partida atual, utilizando o **número de série (SN)** da bomba e os botões físicos da placa.

---

## Controles e Interface

### Botões

- **Botão A (esquerdo — GPIO 0):** lê o próximo cartão com o sensor de cor ou, após um erro (`Strike`), limpa a tentativa e retorna à tela de leitura.
- **Botão B (direito — GPIO 35):** limpa os cartões já lidos quando há de 1 a 3 cartões na tela, ou **valida a sequência** quando os 4 cartões forem lidos.

### Cartões reconhecidos

| Código | Cor |
| --- | --- |
| **VM** | Vermelho |
| **AM** | Amarelo |
| **VD** | Verde |
| **AZ** | Azul |

---

## Como a Ordem Correta é Definida

A sequência alvo é calculada automaticamente a partir do **serial da bomba** (`jogo/serial`):

1. **Critério de ordenação (canal):** soma de todos os algarismos (`0–9`) do serial, módulo `4`:
   - `0`: **Vermelho** normalizado
   - `1`: **Verde** normalizado
   - `2`: **Azul** normalizado
   - `3`: **Intensidade** (`Clear`)

2. **Sentido (crescente ou decrescente):** definido pela paridade do **último algarismo numérico** do serial:
   - **Par:** ordem **crescente** (do menor para o maior valor no critério escolhido).
   - **Ímpar:** ordem **decrescente** (do maior para o menor valor no critério escolhido).

---

### Gráfico de Intensidade e Canais (R, G, B e Clear)

```text
Escala (0 a 30)          0         5         10        15        20        25        30
                         |---------|---------|---------|---------|---------|---------|
1 - Vermelho (VM)
  R (10,00)              ██████████
  G ( 4,00)              ████
  B ( 5,00)              █████
  Intensidade/Clear (16) ████████████████

2 - Amarelo (AM)
  R (13,38)              █████████████▍
  G (12,50)              ████████████▌
  B ( 8,38)              ████████▍
  Intensidade/Clear (30) ██████████████████████████████

3 - Verde (VD)
  R ( 9,62)              █████████▋
  G (13,00)              █████████████
  B ( 8,75)              ████████▊
  Intensidade/Clear (26) ██████████████████████████

4 - Azul (AZ)
  R ( 3,88)              ███▉
  G ( 8,50)              ████████▌
  B (11,62)              ███████████▋
  Intensidade/Clear (22) ██████████████████████
```

## Referências de Leitura e Intensidade por Cartão

Os valores de referência medidos no sensor **APDS-9960** para cada cartão são:

| Cartão | R | G | B | Intensidade (`Clear`) |
| --- | --- | --- | --- | --- |
| **1 — Vermelho (VM)** | 10,00 | 4,00 | 5,00 | 16 |
| **2 — Amarelo (AM)** | 13,38 | 12,50 | 8,38 | 30 |
| **3 — Verde (VD)** | 9,62 | 13,00 | 8,75 | 26 |
| **4 — Azul (AZ)** | 3,88 | 8,50 | 11,62 | 22 |
