#!/bin/bash
#
# Corre o cenario completo (5 aplicacoes em simultaneo) com as 15 combinacoes
# de escalonador x algoritmo de substituicao de paginas:
#   --sched FIFO | RR | MLFQ   x   --vm FIFO | RANDOM | LRU | NRU | CLOCK
#
# Cada execucao usa o run.sh (que arranca o ossim, lanca as aplicacoes e no fim
# termina o ossim com Ctrl-C). Os logs ficam em logs_completo/:
#   logs_completo/ossim_<cores>c_<sched>_<vm>.log   output do simulador
#   logs_completo/apps_<cores>c_<sched>_<vm>.log    output das aplicacoes
#
# No fim de cada execucao mostra um resumo, contado no log do simulador, que
# prova que os mecanismos de cada algoritmo foram exercitados.
#
# Uso:
#   bash testar_combinacoes.sh            # 2 cores (recomendado)
#   bash testar_combinacoes.sh 3          # outro numero de cores
#   bash testar_combinacoes.sh 2 MLFQ     # so as 5 combinacoes de um escalonador
#
# Demora cerca de 15 x 15 s com 2 cores (mais com 1 core).

cd "$(dirname "$0")" || exit 1

CORES=${1:-2}
SCHEDS=${2:-"FIFO RR MLFQ"}
VMS="FIFO RANDOM LRU NRU CLOCK"
VM_ARGS="--pframes 12 --threshold 2"
SCENS="--scen scenarios/completo/cpu_A.csv --scen scenarios/completo/cpu_B.csv \
--scen scenarios/completo/cpu_C.csv --scen scenarios/completo/interativo_D.csv \
--scen scenarios/completo/memoria_E.csv"

mkdir -p logs_completo

# Conta as linhas do log que contem um dado texto.
conta() { grep -c -- "$2" "$1"; }

for s in $SCHEDS; do
    for v in $VMS; do
        echo "=== --cores $CORES --sched $s --vm $v $VM_ARGS ==="
        # $SCENS e $VM_ARGS sem aspas de proposito: sao varias palavras.
        bash run.sh --cores "$CORES" --sched "$s" --vm "$v" $VM_ARGS $SCENS > /dev/null 2>&1

        # O run.sh cria ossim-<data-hora>.log e basic-<data-hora>.log: ficar com
        # os mais recentes e muda-los para logs_completo/ com um nome claro.
        L=$(ls -t ossim-*.log | head -1)
        A=$(ls -t basic-*.log | head -1)
        OL="logs_completo/ossim_${CORES}c_${s}_${v}.log"
        AL="logs_completo/apps_${CORES}c_${s}_${v}.log"
        mv "$L" "$OL"
        mv "$A" "$AL"

        echo "  aplicacoes terminadas : $(grep -c 'finished at time' "$AL") de 5"
        echo "  threads terminadas    : $(conta "$OL" 'thread finished') de $((CORES + 2))"
        echo "  escalonamento         : DISPATCH=$(conta "$OL" DISPATCH)" \
             " RR PREEMPT=$(grep -c 'SCHED RR.*PREEMPT' "$OL")" \
             " MLFQ: RULE1=$(conta "$OL" 'RULE 1') RULE2=$(conta "$OL" 'RULE 2')" \
             " RULE4=$(conta "$OL" 'RULE 4') RULE5=$(conta "$OL" 'RULE 5: priority')"
        echo "  memoria virtual       : EVICT=$(conta "$OL" 'must EVICT')" \
             " SWAP-IN=$(conta "$OL" 'SWAP-IN into') SWAP-OUT=$(conta "$OL" 'SWAP-OUT (written')" \
             " CLEAN=$(conta "$OL" 'is CLEAN') HIT=$(conta "$OL" 'HIT:')" \
             " NRU-reset=$(conta "$OL" 'NRU periodic') CLOCK-2a-oport.=$(conta "$OL" 'second chance')"
        echo "  $(grep ' stats ' "$OL" | tail -1 | sed 's/.*| //')"
        echo
    done
done
echo "Logs em logs_completo/"
