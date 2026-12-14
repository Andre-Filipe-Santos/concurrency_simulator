#permissoes chmod +x <file> ou chmod a+x <file> teste

# Cenario completo para 4 a 5 cores: as mesmas 5 aplicacoes do script_completo.sh,
# lancadas 2 vezes cada (10 aplicacoes ao mesmo tempo, 6 delas CPU-bound).
#
# Porque mais aplicacoes: as decisoes do escalonador so aparecem quando ha mais
# processos prontos do que cores. Cada conjunto de 5 aplicacoes traz 3 processos
# CPU-bound e 24 paginas; por isso, com 4 a 5 cores sao precisos 2 conjuntos
# e 12 frames por conjunto (--pframes 24), para manter a mesma pressao de memoria.
#
# ANTES de correr este script, arrancar o ossim noutro terminal com:
#
#   ./build/ossim --cores 4 --sched <ESCALONADOR> --vm <ALGORITMO> --pframes 24 --threshold 2
#
#   --sched      FIFO | RR | MLFQ
#   --vm         FIFO | RANDOM | LRU | NRU | CLOCK
#   --cores      4 a 5
#
# Exemplos:
#   ./build/ossim --cores 4 --sched FIFO --vm FIFO  --pframes 24 --threshold 2
#   ./build/ossim --cores 4 --sched RR   --vm CLOCK --pframes 24 --threshold 2
#   ./build/ossim --cores 4 --sched MLFQ --vm LRU   --pframes 24 --threshold 2
#
# No fim (quando as 10 aplicacoes terminarem), parar o ossim com Ctrl-C.

./build/application scenarios/completo/cpu_A.csv &
./build/application scenarios/completo/cpu_B.csv &
./build/application scenarios/completo/cpu_C.csv &
./build/application scenarios/completo/interativo_D.csv &
./build/application scenarios/completo/memoria_E.csv &
./build/application scenarios/completo/cpu_A.csv &
./build/application scenarios/completo/cpu_B.csv &
./build/application scenarios/completo/cpu_C.csv &
./build/application scenarios/completo/interativo_D.csv &
./build/application scenarios/completo/memoria_E.csv &
