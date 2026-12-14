# OSSIM — Simulador concorrente de escalonamento e memória virtual

Sistemas Operativos 2026/2027 — Universidade Lusófona — Trabalho Prático 3.

Simulador de um sistema operativo simplificado. Dois programas comunicam por
*socket* UNIX:

- **`application`** — processo de utilizador. Lê um perfil de *bursts* (tempo de
  CPU, E/S e páginas acedidas) de um ficheiro `.csv` e envia pedidos `RUN` /
  `BLOCK` ao simulador.
- **`ossim`** — o "SO": servidor de *sockets*, filas de processos, escalonadores
  (FIFO, RR, MLFQ) e gestão de memória virtual com paginação e *swap* (FIFO,
  RANDOM, LRU, NRU, CLOCK). É **concorrente**: simula vários COREs, cada um numa
  thread própria.

O enunciado está em **[`enunciado.md`](enunciado.md)** e o formato dos ficheiros
`.csv` em **[`FORMATO_CSV.md`](FORMATO_CSV.md)**.

## Threads do `ossim`

O `main()` (em `ossim.c`) cria, com `pthread_create`:

| Thread | Quantas | O que faz |
|---|---|---|
| `core_worker` | uma por CORE (`--cores N`) | Tira processos da `ready_queue` (escalonador), simula o *burst* no seu CORE, trata as páginas acedidas e envia `DONE` |
| `command_worker` | uma | Aceita aplicações e lê os pedidos `RUN`/`BLOCK` (`check_new_commands`): envia `ACK` e põe o processo na `ready_queue` ou na `blocked_queue` |
| `block_worker` | uma | Conta o tempo de E/S dos processos bloqueados e, no fim, envia `DONE` (`check_blocked_queue`) |

O `main` fica à espera de `Ctrl-C` (SIGINT) ou SIGTERM; nessa altura acorda todas
as threads, espera por elas com `pthread_join` e termina.

A sincronização está em `ossim.c` (comentário antes das threads):

- um mutex por estrutura partilhada: `command_lock` (`command_queue`),
  `blocked_lock` (`blocked_queue`), `ready_lock` (`ready_queue` e filas do MLFQ) e
  `vm_lock` (memória virtual);
- duas variáveis de condição: `ready_cond`, onde os cores sem trabalho esperam por
  processos prontos, e `blocked_cond`, onde o `block_worker` espera por processos
  bloqueados;
- quando uma thread precisa de mais do que um lock, pede-os sempre pela mesma
  ordem (`command_lock` -> `blocked_lock` -> `ready_lock` -> `vm_lock`), o que
  impede o deadlock.

## Páginas e frames

- **Página (virtual)** — bloco de memória do ponto de vista do processo. O espaço
  de endereços de cada processo é dividido em páginas, numeradas a partir de **1**.
  São os números que aparecem nos `.csv`. O argumento `--vpages` define quantas
  páginas tem cada processo.
- **Frame (física)** — bloco da RAM real, do mesmo tamanho que uma página. O
  argumento `--pframes` define quantas frames a RAM simulada tem. As frames são
  partilhadas por todos os processos.

Uma página só pode ser usada se estiver numa frame. A tabela de páginas de cada
processo guarda em que frame está cada página. Se não estiver em nenhuma, dá-se
uma **falta de página** (*page fault*): a página é trazida do *swap* (disco) ou
alocada pela primeira vez. Quando há menos frames livres do que `--threshold`, o
**algoritmo de substituição** (`--vm`) escolhe uma frame ocupada e expulsa a página
que lá está. Se essa página estiver **suja** (foi escrita), é gravada em *swap*
(*swap-out*); se estiver limpa, é simplesmente descartada. Trazer uma página de
volta do disco é um *swap-in*.

No `.csv`, uma página positiva (`3`) é uma **leitura** e uma negativa (`-3`) é uma
**escrita** na página 3 (fica suja).

## Compilar e correr no CLion com o Docker DOLOS

O código compila e corre dentro do contentor **DOLOS** (Linux), ao qual o CLion se
liga por SSH (por omissão `aluno@localhost`, porta `2222`).

### 1. Configurar o CLion (uma vez)

1. Ter o contentor DOLOS a correr.
2. **Settings → Build, Execution, Deployment → Toolchains**: acrescentar uma
   *toolchain* **Remote Host** (SSH) para o DOLOS e escolhê-la como predefinida.
3. **Settings → Build, Execution, Deployment → Deployment**, selecionar o servidor
   SFTP do DOLOS:
   - separador **Connection** → *Root path*: `/home/aluno` (botão *Autodetect*);
   - separador **Mappings** → *Deployment path*: `T3`, ou seja `/home/aluno/T3`.
4. **Settings → Build, Execution, Deployment → CMake**, no perfil que usa a
   *toolchain* remota, pôr *Build directory* = `build` (caminho **relativo**, não
   absoluto nem em `/tmp`).

Resultado: fontes em `/home/aluno/T3` e binários em `/home/aluno/T3/build`.

### 2. Compilar

**É preciso compilar os dois programas, `ossim` e `application`, antes de
executar.** No CLion, *Build → Build All*; ou, num terminal do DOLOS:

```sh
cd /home/aluno/T3
cmake -S . -B build && cmake --build build
```

### 3. Executar (dois terminais)

O simulador tem de estar a correr **antes** das aplicações.

**Terminal 1** — o simulador:

```sh
./build/ossim --cores 2 --sched MLFQ --vm LRU --pframes 12 --threshold 2
```

**Terminal 2** — as aplicações, com um dos scripts (ver "Cenários e scripts"):

```sh
./script_completo.sh
```

Os scripts lançam cada aplicação em segundo plano (`&`), por isso o terminal volta
logo ao *prompt* enquanto as aplicações correm. Os scripts precisam de permissão de
execução (uma vez): `chmod +x *.sh`.

`Ctrl-C` no terminal 1 termina o simulador. Cada `application` imprime `Elapsed`,
`CPU` e `BLOCKED` (segundos) quando termina, e o `ossim` imprime, sempre que um
processo termina, os totais da memória virtual desde o arranque:

```
FIFO stats (all processes since the simulator started): accesses=122 faults=73 swap-in=49 swap-out=37 fault-rate=0.598
```

## Argumentos do `ossim`

| Argumento | Valor por omissão | Significado |
|---|---|---|
| `--sched ALGO` | `FIFO` | Escalonador: `FIFO`, `RR` (*time slice* 500 ms) ou `MLFQ` (3 filas, Q2 = prioridade máxima; *time slices* 250, 500 e 1000 ms; *boost* de 5 em 5 s). |
| `--vm ALGO` | `FIFO` | Substituição de páginas: `FIFO`, `RANDOM`, `LRU`, `NRU` ou `CLOCK`. |
| `--cores N` | `1` | Nº de COREs simulados = nº de threads `core_worker` (1 a 16). |
| `--vpages N` | `16` | Nº de páginas virtuais de cada processo (≥ 1). As páginas dos `.csv` têm de estar entre 1 e `N`. |
| `--pframes N` | `10` | Nº de frames físicas da RAM simulada (≥ 1). |
| `--threshold N` | `3` | Nº mínimo de frames livres a manter (≥ 0). Antes de cada acesso, enquanto houver menos de `N` frames livres, é despejada uma página. |
| `--help` | — | Mostra a utilização e termina. |

Os parâmetros do MLFQ e do RR são `#define` em `scheduler.h`.

## Mensagens do simulador

Cada thread escreve o seu nome e o seu TID quando arranca:

```
[CORE 0] core_worker thread started (tid=1575)
```

As mensagens do escalonador indicam o tempo, o core e a decisão (no MLFQ, a regra
aplicada):

```
[  1020 ms] [CORE 1] RR: PID 1579 time slice expired (500/1200 ms done) -> preempted, ...
[  1530 ms] [CORE 0] MLFQ: RULE 4: PID 1581 used the 250 ms time slice of Q2 -> demoted to Q1
```

As mensagens do `command_worker` começam por `[COMMAND]` e as do `block_worker`
por `[BLOCK]`. As mensagens da memória virtual (faltas de página, despejos,
páginas *dirty*/*clean*, estatísticas) são as do Trabalho 2 e indicam o PID.

## Cenários e scripts

### Cenário completo (várias aplicações em simultâneo)

Os 5 ficheiros de `scenarios/completo/` foram desenhados para mostrar **todas** as
decisões de **qualquer** combinação `--sched` × `--vm`. O início de cada ficheiro
explica o que ele provoca em cada algoritmo.

| Aplicação | Perfil | Para que serve |
|---|---|---|
| `cpu_A.csv`, `cpu_B.csv`, `cpu_C.csv` | CPU-bound (*bursts* de 1200–1500 ms) | Fila de espera no FIFO, preempção no RR, descida de fila e RR em Q0 no MLFQ |
| `interativo_D.csv` | 100 ms de CPU + 300 ms de E/S | Preempção por prioridade (regra 1) e descida pela soma do CPU (regra 4) do MLFQ |
| `memoria_E.csv` | padrão 80-20 com escritas | Despejos, *swap-in*, *swap-out*, páginas *dirty* e *clean* |

As decisões do escalonador só aparecem quando há mais processos prontos do que
cores, por isso há um script para cada gama de cores (as mesmas 5 aplicações,
lançadas mais vezes) e 12 frames por cada conjunto de 5 aplicações:

| Cores | Script | Aplicações | Arrancar o `ossim` com |
|---|---|---|---|
| 1 a 3 | `./script_completo.sh` | 5 | `--cores 2 --pframes 12 --threshold 2` |
| 4 a 5 | `./script_completo_4a5cores.sh` | 10 | `--cores 4 --pframes 24 --threshold 2` |
| 6 a 8 | `./script_completo_6a8cores.sh` | 15 | `--cores 8 --pframes 36 --threshold 2` |

### Cenários de uma aplicação (comparar os algoritmos de substituição)

Com uma única aplicação, a sequência de acessos é sempre a mesma, por isso servem
para comparar os algoritmos `--vm` entre si (slides 111–113 do SO-03). Correr com
`--pframes 5 --threshold 1`:

| Script | Cenário | Resultado esperado |
|---|---|---|
| `./script_sequencial.sh` | ciclo de 5 páginas, maior do que a memória | FIFO e LRU falham sempre; RANDOM é melhor |
| `./script_sem_localidade.sh` | acessos ao acaso | nenhum algoritmo se destaca |
| `./script_workload_80_20.sh` | 80% dos acessos a 2 páginas | o LRU é o melhor |

Os ficheiros `scenarios/cpu_longo.csv` e `scenarios/interativo.csv` (um processo
CPU-bound e um interativo) podem ser lançados à mão em conjunto, com 1 core, para
ver a preempção no RR e as regras do MLFQ (ver o início de cada ficheiro).

Para criar outros cenários, ver `FORMATO_CSV.md`.

### Script `run.sh`: correr tudo de uma vez

O `run.sh` arranca o `ossim`, corre a(s) `application`, termina o simulador no fim e
guarda o output em ficheiros de log (na pasta atual):

- `ossim-<data-hora>.log` — output do simulador (inclui a linha `stats`);
- `basic-<data-hora>.log` — output da(s) aplicação(ões).

Qualquer argumento do `ossim` pode ser passado ao script; cada `--scen` indica o
`.csv` de uma aplicação (pode repetir). Sem argumentos (ou com `--help`) mostra a
ajuda.

```sh
./run.sh --pframes 5 --threshold 1 --vm LRU --scen scenarios/workload_80_20.csv
./run.sh --cores 2 --sched MLFQ --vm LRU --pframes 12 --threshold 2 \
         --scen scenarios/completo/cpu_A.csv --scen scenarios/completo/interativo_D.csv
```

Procura os binários em `build/` e depois em `cmake-build-debug/`; para usar outra
pasta, `BUILD_DIR=minha-pasta ./run.sh ...`.

## Entrega

Gerar o `entrega.zip` (fontes, `CMakeLists.txt`, scripts e cenários) e submeter esse
ficheiro no Moodle, juntamente com o relatório:

```sh
cmake -S . -B build
cmake --build build --target archive     # cria build/entrega.zip
```

O zip fica na pasta de *build* (`build/entrega.zip`, ou `cmake-build-debug/entrega.zip`
se for essa a pasta que o CLion usa). Para o trazer do DOLOS para o seu computador,
a partir de um terminal local:

```sh
scp -P 2222 aluno@localhost:T3/build/entrega.zip .
```

Também pode descarregá-lo pelo CLion: **Tools → Deployment → Browse Remote Host**,
abrir `T3/build`, botão direito em `entrega.zip` → *Download to...*.

Confira o conteúdo antes de submeter: `unzip -l entrega.zip`.

## Protocolo `application` ⇄ `ossim`

```
Simulador                           Aplicações
   |                                    |
   | <---- App1 RUN (tempo, páginas) -- |
   | ----- App1 ACK (relógio) --------> |
   | <---- App2 RUN (tempo, páginas) -- |
   | ----- App2 ACK (relógio) --------> |
   | ----- App1 DONE (relógio) -------> |
   | <---- App1 BLOCK (tempo) --------- |
   | ----- App1 ACK (relógio) --------> |
   | ----- App2 DONE (relógio) -------> |
   | <---- App2 BLOCK (tempo) --------- |
   | ----- App2 ACK (relógio) --------> |
```

A mensagem `RUN` transporta a lista de páginas virtuais acedidas no *burst*
(ver `FORMATO_CSV.md`). O `ACK` é enviado sempre antes do `DONE` do mesmo pedido.
