#permissoes chmod +x <file> ou chmod a+x <file> teste

# Cenario completo: 5 aplicacoes lancadas ao mesmo tempo (&).
#
# ANTES de correr este script, arrancar o ossim noutro terminal com:
#
#   ./build/ossim --cores 2 --sched <ESCALONADOR> --vm <ALGORITMO> --pframes 12 --threshold 2
#
#   --sched      FIFO | RR | MLFQ                   (escalonador a demonstrar)
#   --vm         FIFO | RANDOM | LRU | NRU | CLOCK  (substituicao de paginas a demonstrar)
#   --cores 2    2 cores: ha sempre mais processos prontos do que cores, por isso
#                aparecem todas as decisoes (tambem funciona com --cores 1 ou 3)
#   --pframes 12 12 frames fisicas para as paginas dos 5 processos -> ha pressao
#                de memoria (despejos, swap-in, swap-out)
#   --threshold 2  manter pelo menos 2 frames livres antes de cada acesso
#   (--vpages fica no valor por omissao, 16 paginas virtuais por processo)
#
# Exemplos:
#   ./build/ossim --cores 2 --sched FIFO --vm FIFO   --pframes 12 --threshold 2
#   ./build/ossim --cores 2 --sched RR   --vm CLOCK  --pframes 12 --threshold 2
#   ./build/ossim --cores 2 --sched MLFQ --vm LRU    --pframes 12 --threshold 2
#
# No CLion: colocar os mesmos argumentos em Run > Edit Configurations > ossim >
# Program arguments (ex.: --cores 2 --sched MLFQ --vm LRU --pframes 12 --threshold 2).
#
# MAIS CORES: as decisoes do escalonador so aparecem quando ha mais processos
# prontos do que cores. Cada conjunto destas 5 aplicacoes traz 3 processos
# CPU-bound (e 24 paginas), por isso, para mais cores, ha um script com mais
# aplicacoes e 12 frames por cada conjunto:
#
#   --cores 1 a 3   ./script_completo.sh            (5 aplicacoes)   --pframes 12
#   --cores 4 a 5   ./script_completo_4a5cores.sh   (10 aplicacoes)  --pframes 24
#   --cores 6 a 8   ./script_completo_6a8cores.sh   (15 aplicacoes)  --pframes 36
#
# No fim (quando as aplicacoes terminarem), parar o ossim com Ctrl-C.

./build/application scenarios/completo/cpu_A.csv &
./build/application scenarios/completo/cpu_B.csv &
./build/application scenarios/completo/cpu_C.csv &
./build/application scenarios/completo/interativo_D.csv &
./build/application scenarios/completo/memoria_E.csv &
