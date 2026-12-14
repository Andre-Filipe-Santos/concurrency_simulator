#permissoes chmod +x <file> ou chmod a+x <file> teste

# Cenario completo para 6 a 8 cores: as mesmas 5 aplicacoes do script_completo.sh,
# lancadas 3 vezes cada (15 aplicacoes ao mesmo tempo, 9 delas CPU-bound).
#
# Porque mais aplicacoes: as decisoes do escalonador so aparecem quando ha mais
# processos prontos do que cores. Cada conjunto de 5 aplicacoes traz 3 processos
# CPU-bound e 24 paginas; por isso, com 6 a 8 cores sao precisos 3 conjuntos
# e 12 frames por conjunto (--pframes 36), para manter a mesma pressao de memoria.
#
# ANTES de correr este script, arrancar o ossim noutro terminal com:
#
#   ./build/ossim --cores 8 --sched <ESCALONADOR> --vm <ALGORITMO> --pframes 36 --threshold 2
#
#   --sched      FIFO | RR | MLFQ
#   --vm         FIFO | RANDOM | LRU | NRU | CLOCK
#   --cores      6 a 8
#
# Exemplos:
#   ./build/ossim --cores 8 --sched FIFO --vm FIFO  --pframes 36 --threshold 2
#   ./build/ossim --cores 8 --sched RR   --vm CLOCK --pframes 36 --threshold 2
#   ./build/ossim --cores 8 --sched MLFQ --vm LRU   --pframes 36 --threshold 2
#
# No fim (quando as 15 aplicacoes terminarem), parar o ossim com Ctrl-C.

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
./build/application scenarios/completo/cpu_A.csv &
./build/application scenarios/completo/cpu_B.csv &
./build/application scenarios/completo/cpu_C.csv &
./build/application scenarios/completo/interativo_D.csv &
./build/application scenarios/completo/memoria_E.csv &
