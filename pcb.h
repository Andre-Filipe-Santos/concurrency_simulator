//
// Created by Martijn Kuipers on 20/10/2025.
//

#ifndef PCB_H
#define PCB_H
#include <stdint.h>

#include "msg.h"
#include "virtmem_types.h"

typedef enum  {
    TASK_COMMAND = 0,   // Task has connected and is waiting for instructions
    TASK_BLOCKED,       // Task is blocked (waiting/IO wait)
    TASK_RUNNING,       // Task is in the ready queue or currently running
    TASK_STOPPED,       // Task has finished execution (sent DONE), waiting for more messages
    TASK_TERMINATED,    // Task has been terminated and will be removed
} task_status_en;

// Define the Process Control Block (PCB) structure
typedef struct pcb_st{
    int32_t pid;                   // Process ID
    task_status_en status;         // Current status of the task defined by the pcb
    uint32_t time_ms;              // Time requested by application in milliseconds
    uint32_t ellapsed_time_ms;     // Time ellapsed since start in milliseconds
    uint32_t slice_start_ms;       // Time when the current time slice started
    uint32_t slice_used_ms;        // CPU time used in the current time slice (RR/MLFQ)
    uint32_t sockfd;               // Socket file descriptor for communication with the application
    uint32_t last_update_time_ms;  // Last time the PCB was updated

    // MLFQ (TP3): fila/nível de prioridade atual (número maior = prioridade mais
    // alta, como nos slides: Q2 > Q1 > Q0) e tempo de CPU já
    // gasto (somado) nesta fila. Mantém-se entre bursts (regra 4: "mesmo que
    // tenha feito E/S pelo meio").
    int mlfq_level;
    uint32_t mlfq_used_ms;
    uint32_t mlfq_boost_epoch;     // último priority boost (regra 5) já aplicado a este PCB

    page_info_t requested_pages;   // Pages requested by the application in the current burst
    page_table_t page_table;       // Page table of the application
} pcb_t;

#endif //PCB_H
