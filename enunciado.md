# Sistemas Operativos 2026/27 — Trabalho Prático 3

## Simulador concorrente

Data limite de entrega: 13 de dezembro de 2026, às 23h59

## 1 Objetivo do trabalho

Neste terceiro trabalho prático, os estudantes devem usar como base o simulador de
escalonamento e memória virtual do trabalho 2 e acrescentar-lhe as seguintes características.

1. **Suportar vários COREs**

   O simulador deve passar a suportar vários COREs. A execução de um burst de CPU de uma
   aplicação pode ser simulada num CORE e outro burst de outra aplicação pode ser simulada
   noutro CORE simultaneamente.

2. **Tornar o simulador concorrente**

   O simulador deve passar a ter várias threads:

   a. Uma thread para cada CORE do simulador (core_worker). Por exemplo, numa
      simulação de 2 COREs, haverá 2 threads core_worker, uma para o CORE 0 e outra
      para o CORE 1. Cada thread core_worker obtém um comando da fila de comandos
      (ready_queue) e executa a simulação desse comando no seu CORE

   b. Uma thread para obter os comandos (command_worker) e colocá-los na fila de
      comandos (ready_queue) – rotina check_new_commands

   c. Uma thread para processar o fim das operações block – rotina check_blocked_queue
      (block_worker)

   O número de cores deve ser indicado como parâmetro passado na execução do simulador
   (ex: "--cores 2").

3. **Programar a sincronização**

   Devido ao servidor ser concorrente, é necessário programar corretamente dois tipos de
   sincronização:

   a. Exclusão mútua no acesso a estruturas de dados partilhadas

   b. Sincronização na espera por condições (ex: existência de um comando na
      ready_queue)

## 2 Simulador e aplicação

São fornecidos os seguintes componentes:

1. O código base do simulador com a implementação do algoritmo de escalonamento FIFO e
   a implementação do algoritmo de substituição de páginas FIFO
2. O código base da aplicação
3. 1 ficheiro de input básico
4. Um script para executar a aplicação

Este código do simulador e da aplicação deve ser compreendido pelos estudantes, analisando a
documentação de suporte e o código do simulador e aplicação, para entenderem o seu
funcionamento e como atuam os algoritmos de escalonamento.

## 3 Trabalho a realizar

Os estudantes têm de realizar, entregar e apresentar os seguintes componentes:

1. Acrescentar ao simulador os algoritmos de escalonamento RR e MLFQ e os algoritmos de
   substituição de páginas VM_RANDOM, VM_LRU, VM_NRU e VM_CLOCK. O algoritmo a
   utilizar deve ser definido como um parâmetro passado na execução do simulador ("--sched
   FIFO", "--sched RR", "--sched MLFQ"; "--vm FIFO", "--vm RANDOM", "--vm LRU", "--vm
   NRU", "--vm CLOCK"). Podem e devem usar como base o vosso Trabalho Prático 2.

2. Modificar o programa principal do simulador (main() no ficheiro ossim.c) para criar os 3 tipos
   de threads indicados (core_worker, command_worker, block_worker). O número de cores
   deve ser indicado como parâmetro passado na execução do simulador (ex: "--cores 2").

3. Introduzir a sincronização nas estruturas de dados partilhadas, usando locks ou rwlocks.
   Introduzir a sincronização para esperar e assinalar condições, usando variáveis de condição.

4. Conceber e criar ficheiros de input que permitam evidenciar o correto funcionamento do
   simulador com qualquer combinação de algoritmo escalonador e substituição de páginas
   (ex: FIFO / LRU, RR / NRU, etc).

5. Conceber e criar ficheiros de input e scripts que executem várias aplicações
   simultaneamente.

6. Demonstrar que o simulador está a executar corretamente o algoritmo de escalonamento e
   o algoritmo de substituição de páginas e que está a usar as várias threads indicadas. Para
   isso será necessário acrescentar printf's adequados no simulador.

## 4 Entrega e avaliação

O trabalho é feito individualmente ou por grupos de 2 estudantes.

A entrega deve consistir num ficheiro zip com o código desenvolvido pelos estudantes e um
relatório. O código a entregar contém o código base fornecido, estendido com as funcionalidades
necessárias para implementar os algoritmos pedidos, e os ficheiros de input usados para
demonstrar os vários algoritmos.

O relatório deve conter o seguinte:

1. Identificação dos autores do trabalho
2. Identificação do repositório GitHub onde está o trabalho
3. Descrição da forma de lançamento das threads no ossim
4. Descrição e justificação dos mecanismos de sincronização utilizados

## 5 Defesa do trabalho

A defesa do trabalho é feita de forma presencial, oral e individual, mesmo que o trabalho tenha sido
feito em grupo. Na defesa oral, é responsabilidade do estudante demonstrar o seu domínio completo
do trabalho, explicar o seu funcionamento, demonstrar que ele funciona corretamente e justificar os
resultados apresentados, independentemente de ter ou não usado ferramentas de IA na sua
elaboração.

É esperado que cada estudante consiga demonstrar o seguinte durante a defesa do trabalho:

1. Executar o simulador e aplicações para os vários algoritmos e cenários
2. Explicar e justificar os ficheiros de input entregues
3. Demonstrar a correção da execução dos vários algoritmos, evidenciando os momentos em
   que são tomadas decisões de escalonamento e substituição de páginas e demonstrar que
   são tomadas as decisões corretas
4. Mostrar como são lançadas as várias threads e demonstrar a sua execução como threads
   independentes
5. Explicar e justificar os mecanismos de sincronização utilizados, comparando as opções
   tomadas com outras alternativas possíveis

## 6 Datas de entrega e defesa

A entrega do trabalho será feita no Moodle até às 23h59m de domingo 13 de dezembro 2026
(horário de Lisboa). A defesa e discussão do trabalho será feita no horário da aula prática da
semana de 14 a 18 de dezembro 2026 (nesta semana já não há aulas, mas as discussões serão
no horário e sala habituais dessas aulas).
