#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <unistd.h>
#include <sys/wait.h>

#define MAX_CMD 256
#define MAX_ARGS 50
#define MAX_PIPES 5
#define MEM_SIZE 1024

typedef enum { NEW, READY, RUNNING, TERMINATED } pstate;

typedef struct pcb {
    char pid[20];
    int burst;
    int blocks;
    int remaining;
    pstate state;
    struct pcb *next;
} PCB;

PCB *plist = NULL;

typedef struct memblock {
    int start;
    int size;
    char pid[20]; // "-1" libre
    struct memblock *next;
} MemBlock;

MemBlock *memory = NULL;

/******************* UTILIDADES *******************/
void trim(char *s) {
    while (*s == ' ' || *s == '\t') s++;
    char *end = s + strlen(s) - 1;
    while (end >= s && (*end==' ' || *end=='\n')) { *end = '\0'; end--; }
}

void parse_args(char *cmd, char *argv[]) {
    trim(cmd);
    int i = 0;
    char *token = strtok(cmd, " \t");
    while (token && i < MAX_ARGS-1) { argv[i++] = token; token = strtok(NULL, " \t"); }
    argv[i] = NULL;
}

int parse_pipes(char *line, char *commands[]) {
    int count = 0;
    char *token = strtok(line, "|");
    while (token && count < MAX_PIPES) { trim(token); commands[count++] = token; token = strtok(NULL, "|"); }
    commands[count] = NULL;
    return count;
}

void execute_pipeline(char *commands[], int ncmd) {
    int pipefd[2], in = 0;
    for (int i = 0; i < ncmd; i++) {
        char *argv[MAX_ARGS];
        parse_args(commands[i], argv);
        pipe(pipefd);
        if (fork() == 0) {
            dup2(in, 0);
            if (i < ncmd - 1) dup2(pipefd[1], 1);
            close(pipefd[0]);
            execvp(argv[0], argv);
            perror("execvp");
            exit(1);
        }
        close(pipefd[1]);
        in = pipefd[0];
        wait(NULL);
    }
}

/******************* PROCESOS *******************/
PCB *findp(char *id) { PCB *p=plist; while(p){if(strcmp(p->pid,id)==0) return p;p=p->next;} return NULL; }

void mkprocess(char **args) {
    if(!args[1]||!args[2]||!args[3]) { printf("Uso: mkprocess <id> <burst> <bloques>\n"); return; }
    if(findp(args[1])) { printf("Proceso %s ya existe.\n", args[1]); return; }
    PCB *p = malloc(sizeof(PCB));
    strcpy(p->pid, args[1]);
    p->burst = atoi(args[2]);
    p->blocks = atoi(args[3]);
    p->remaining = p->burst;
    p->state = NEW;
    p->next = NULL;
    if(!plist) plist = p;
    else {
        PCB *temp = plist;
        while(temp->next) temp = temp->next;
        temp->next = p;
    }
    printf("Proceso %s creado (burst=%d, bloques=%d, estado=NEW)\n", p->pid, p->burst, p->blocks);
}

void lstprocess() {
    PCB *p=plist;
    printf("PID\tBurst\tBloques\tEstado\n");
    while(p){
        printf("%s\t%d\t%d\t", p->pid, p->burst, p->blocks);
        if(p->state==NEW) printf("NEW");
        else if(p->state==READY) printf("READY");
        else if(p->state==RUNNING) printf("RUN");
        else if(p->state==TERMINATED) printf("TERM");
        printf("\n");
        p=p->next;
    }
}

void my_kill(char **args) {
    if(!args[1]){ printf("Uso: my_kill <id>\n"); return; }
    PCB *p=plist,*prev=NULL;
    while(p){
        if(strcmp(p->pid,args[1])==0){
            // Liberar memoria si el proceso estaba en READY o RUNNING
            if(p->state == READY || p->state == RUNNING) {
                MemBlock *m = memory;
                while(m) { 
                    if(strcmp(m->pid, p->pid) == 0) { 
                        strcpy(m->pid, "-1"); 
                    }
                    m = m->next;
                }
            }
            
            if(prev) prev->next = p->next;
            else plist = p->next;
            free(p);
            printf("Proceso %s eliminado.\n", args[1]);
            return;
        }
        prev = p;
        p = p->next;
    }
    printf("Proceso %s no encontrado.\n", args[1]);
}

/******************* MEMORIA *******************/
void init_mem(){
    memory = malloc(sizeof(MemBlock));
    memory->start = 0;
    memory->size = MEM_SIZE;
    strcpy(memory->pid, "-1");
    memory->next = NULL;
}

void merge_memory() {
    MemBlock *current = memory;
    while(current != NULL && current->next != NULL) {
        if(strcmp(current->pid, "-1") == 0 && strcmp(current->next->pid, "-1") == 0) {
            // Fusionar bloques libres consecutivos
            current->size += current->next->size;
            MemBlock *to_delete = current->next;
            current->next = to_delete->next;
            free(to_delete);
            // No avanzar current para verificar si hay más bloques libres consecutivos
        } else {
            current = current->next;
        }
    }
}

void split_block(MemBlock *m, char *pid, int size){
    if(m->size == size){ 
        strcpy(m->pid, pid); 
        return; 
    }
    MemBlock *nuevo = malloc(sizeof(MemBlock));
    nuevo->start = m->start + size;
    nuevo->size = m->size - size;
    strcpy(nuevo->pid, "-1");
    nuevo->next = m->next;
    m->size = size;
    strcpy(m->pid, pid);
    m->next = nuevo;
}

MemBlock *find_fit(int size, char *method){
    MemBlock *m = memory, *best = NULL, *worst = NULL, *first = NULL;
    while(m){
        if(strcmp(m->pid, "-1") == 0 && m->size >= size){
            if(!first) first = m;
            if(!best || m->size < best->size) best = m;
            if(!worst || m->size > worst->size) worst = m;
        }
        m = m->next;
    }
    if(!strcmp(method, "first")) return first;
    if(!strcmp(method, "best")) return best;
    if(!strcmp(method, "worst")) return worst;
    return NULL;
}

void alloc(char **args){
    if(!args[1] || !args[2]){ printf("Uso: alloc <pid> <first|best|worst>\n"); return; }
    PCB *p = findp(args[1]);
    if(!p){ printf("Proceso %s no existe\n", args[1]); return; }
    if(p->state == READY || p->state == RUNNING){ printf("Proceso %s ya está en memoria\n", args[1]); return; }
    MemBlock *spot = find_fit(p->blocks, args[2]);
    if(!spot){ printf("No hay espacio en memoria para %s\n", args[1]); return; }
    split_block(spot, args[1], p->blocks);
    p->state = READY;
    printf("Proceso %s cargado en memoria con %s-fit\n", p->pid, args[2]);
}

void free_mem(char **args){
    if(!args[1]){ printf("Uso: free <pid>\n"); return; }
    PCB *p = findp(args[1]);
    if(!p){ printf("Proceso %s no existe\n", args[1]); return; }
    if(p->state != READY && p->state != RUNNING){ printf("Proceso %s no está en memoria\n", args[1]); return; }
    
    MemBlock *m = memory;
    int freed = 0;
    while(m){ 
        if(strcmp(m->pid, p->pid) == 0){ 
            strcpy(m->pid, "-1"); 
            freed = 1;
        }
        m = m->next;
    }
    
    if(freed) {
        p->state = TERMINATED;
        printf("Memoria liberada para %s\n", p->pid);
    } else {
        printf("No se encontró memoria asignada al proceso %s\n", args[1]);
    }
}

void mstatus(){
    MemBlock *m = memory;
    printf("=== ESTADO DE MEMORIA ===\n");
    printf("Base\tLímite\tTamaño\tEstado\tProceso\n");
    printf("-----\t------\t------\t------\t-------\n");
    while(m){
        int limite = m->start + m->size - 1;
        printf("%d\t%d\t%d\t", m->start, limite, m->size);
        if(strcmp(m->pid, "-1") == 0) {
            printf("LIBRE\t---\n");
        } else {
            printf("OCUPADO\t%s\n", m->pid);
        }
        m = m->next;
    }
}

void compact(){
    // Crear una nueva lista de memoria
    MemBlock *new_memory = NULL;
    MemBlock *last_block = NULL;
    int current_pos = 0;
    
    // Primero colocar todos los procesos que están en READY o RUNNING
    PCB *p = plist;
    while(p != NULL) {
        if(p->state == READY || p->state == RUNNING) {
            MemBlock *new_block = malloc(sizeof(MemBlock));
            new_block->start = current_pos;
            new_block->size = p->blocks;
            strcpy(new_block->pid, p->pid);
            new_block->next = NULL;
            
            current_pos += p->blocks;
            
            if(new_memory == NULL) {
                new_memory = new_block;
                last_block = new_block;
            } else {
                last_block->next = new_block;
                last_block = new_block;
            }
        }
        p = p->next;
    }
    
    // Agregar el bloque libre final si hay espacio
    if(current_pos < MEM_SIZE) {
        MemBlock *free_block = malloc(sizeof(MemBlock));
        free_block->start = current_pos;
        free_block->size = MEM_SIZE - current_pos;
        strcpy(free_block->pid, "-1");
        free_block->next = NULL;
        
        if(new_memory == NULL) {
            new_memory = free_block;
        } else {
            last_block->next = free_block;
        }
    }
    
    // Liberar la memoria vieja
    MemBlock *old_memory = memory;
    while(old_memory != NULL) {
        MemBlock *temp = old_memory;
        old_memory = old_memory->next;
        free(temp);
    }
    
    // Asignar la nueva memoria
    memory = new_memory;
    printf("Memoria compactada. Procesos en READY reorganizados.\n");
}

/******************* PLANIFICADORES CORREGIDOS *******************/
typedef struct stats { 
    char pid[20]; 
    int burst;
    int waiting; 
    int turnaround; 
    struct stats *next; 
} Stats;

Stats *stats_head = NULL;
Stats *stats_tail = NULL;

void add_stats(char *pid, int burst, int wt, int tat){
    Stats *s = malloc(sizeof(Stats));
    strcpy(s->pid, pid); 
    s->burst = burst;
    s->waiting = wt; 
    s->turnaround = tat; 
    s->next = NULL;
    
    if(stats_head == NULL) {
        stats_head = s;
        stats_tail = s;
    } else {
        stats_tail->next = s;
        stats_tail = s;
    }
}

void show_stats(){
    Stats *s = stats_head; 
    double sumWT = 0, sumTAT = 0; 
    int count = 0;
    printf("PID\tBurst\tWT\tTAT\n");
    while(s){ 
        printf("%s\t%d\t%d\t%d\n", s->pid, s->burst, s->waiting, s->turnaround); 
        sumWT += s->waiting; 
        sumTAT += s->turnaround; 
        count++; 
        s = s->next;
    }
    if(count > 0){ 
        printf("WT promedio: %.2f, TAT promedio: %.2f\n", sumWT / count, sumTAT / count);
    }
}

void reset_stats(){ 
    Stats *s = stats_head, *tmp; 
    while(s){ 
        tmp = s; 
        s = s->next; 
        free(tmp);
    } 
    stats_head = NULL;
    stats_tail = NULL;
}

int ready_count(){
    PCB *p = plist; 
    int cnt = 0;
    while(p){ 
        if(p->state == READY) cnt++; 
        p = p->next;
    }
    return cnt;
}

void FCFS() {
    if(ready_count() == 0){ printf("No hay procesos en memoria READY.\n"); return; }
    
    reset_stats();
    printf("=== FCFS ===\n");
    
    // Crear lista de procesos READY
    PCB *arr[50]; 
    int n = 0;
    PCB *p = plist;
    while(p) { 
        if(p->state == READY) { 
            arr[n++] = p;
        }
        p = p->next;
    }
    
    int time = 0;
    for(int i = 0; i < n; i++) {
        printf("[t=%d] -> %s entra al CPU\n", time, arr[i]->pid);
        int wt = time;
        time += arr[i]->burst;
        int tat = time;
        printf("[t=%d] <- %s sale del CPU\n", time, arr[i]->pid);
        
        add_stats(arr[i]->pid, arr[i]->burst, wt, tat);
        arr[i]->state = TERMINATED;
        
        // Liberar memoria del proceso terminado
        MemBlock *m = memory;
        while(m) { 
            if(strcmp(m->pid, arr[i]->pid) == 0) { 
                strcpy(m->pid, "-1"); 
            }
            m = m->next;
        }
    }
    
    show_stats();
}

void SJF() {
    if(ready_count() == 0){ printf("No hay procesos en memoria READY.\n"); return; }
    
    reset_stats();
    printf("=== SJF ===\n");
    
    // Crear lista de procesos READY y ordenar por burst
    PCB *arr[50]; 
    int n = 0;
    PCB *p = plist;
    while(p) { 
        if(p->state == READY) { 
            arr[n++] = p;
        }
        p = p->next;
    }
    
    // Ordenar por burst time (menor a mayor)
    for(int i = 0; i < n-1; i++) {
        for(int j = 0; j < n-i-1; j++) {
            if(arr[j]->burst > arr[j+1]->burst) {
                PCB *tmp = arr[j];
                arr[j] = arr[j+1];
                arr[j+1] = tmp;
            }
        }
    }
    
    int time = 0;
    for(int i = 0; i < n; i++) {
        printf("[t=%d] -> %s entra al CPU\n", time, arr[i]->pid);
        int wt = time;
        time += arr[i]->burst;
        int tat = time;
        printf("[t=%d] <- %s sale del CPU\n", time, arr[i]->pid);
        
        add_stats(arr[i]->pid, arr[i]->burst, wt, tat);
        arr[i]->state = TERMINATED;
        
        // Liberar memoria del proceso terminado
        MemBlock *m = memory;
        while(m) { 
            if(strcmp(m->pid, arr[i]->pid) == 0) { 
                strcpy(m->pid, "-1"); 
            }
            m = m->next;
        }
    }
    
    show_stats();
}

void RR() {
    if(ready_count() == 0){ printf("No hay procesos en memoria READY.\n"); return; }
    
    reset_stats();
    printf("=== RR (q=10) ===\n");
    
    // Crear lista de procesos READY
    PCB *arr[50]; 
    int n = 0;
    PCB *p = plist;
    while(p) { 
        if(p->state == READY) { 
            arr[n++] = p;
        }
        p = p->next;
    }
    
    int remaining[50];
    int waiting[50] = {0};
    int turnaround[50] = {0};
    
    // Inicializar remaining times
    for(int i = 0; i < n; i++) {
        remaining[i] = arr[i]->burst;
        waiting[i] = 0;
    }
    
    int time = 0;
    int done = 0;
    int quantum = 10;
    
    while(done < n) {
        for(int i = 0; i < n; i++) {
            if(remaining[i] > 0) {
                printf("[t=%d] -> %s entra al CPU\n", time, arr[i]->pid);
                
                if(remaining[i] > quantum) {
                    // Actualizar waiting time de otros procesos
                    for(int j = 0; j < n; j++) {
                        if(j != i && remaining[j] > 0) {
                            waiting[j] += quantum;
                        }
                    }
                    remaining[i] -= quantum;
                    time += quantum;
                } else {
                    // Actualizar waiting time de otros procesos
                    for(int j = 0; j < n; j++) {
                        if(j != i && remaining[j] > 0) {
                            waiting[j] += remaining[i];
                        }
                    }
                    time += remaining[i];
                    remaining[i] = 0;
                    turnaround[i] = time;
                    done++;
                    
                    // Liberar memoria del proceso terminado
                    MemBlock *m = memory;
                    while(m) { 
                        if(strcmp(m->pid, arr[i]->pid) == 0) { 
                            strcpy(m->pid, "-1"); 
                        }
                        m = m->next;
                    }
                }
                
                printf("[t=%d] <- %s sale del CPU\n", time, arr[i]->pid);
            }
        }
    }
    
    // Actualizar estados y estadísticas
    for(int i = 0; i < n; i++) {
        add_stats(arr[i]->pid, arr[i]->burst, waiting[i], turnaround[i]);
        arr[i]->state = TERMINATED;
    }
    
    show_stats();
}

/******************* EJECUTAR COMANDOS INTERNOS *******************/
int internal(char *argv[]){
    if(!argv[0]) return 1;
    if(!strcmp(argv[0], "exit") || !strcmp(argv[0], "quit")) exit(0);
    if(!strcmp(argv[0], "mkprocess")){ mkprocess(argv); return 1;}
    if(!strcmp(argv[0], "lstprocess")){ lstprocess(); return 1;}
    if(!strcmp(argv[0], "my_kill")){ my_kill(argv); return 1;}
    if(!strcmp(argv[0], "alloc")){ alloc(argv); return 1;}
    if(!strcmp(argv[0], "free")){ free_mem(argv); return 1;}
    if(!strcmp(argv[0], "mstatus")){ mstatus(); return 1;}
    if(!strcmp(argv[0], "compact")){ compact(); return 1;}
    if(!strcmp(argv[0], "FCFS")){ FCFS(); return 1;}
    if(!strcmp(argv[0], "SJF")){ SJF(); return 1;}
    if(!strcmp(argv[0], "RR")){ RR(); return 1;}
    return 0;
}

/******************* MAIN *******************/
int main(){
    init_mem();
    char line[MAX_CMD];
    while(1){
        printf("shelluis> ");
        if(!fgets(line, sizeof(line), stdin)) break;
        trim(line);
        char *commands[MAX_PIPES+1];
        int ncmd = parse_pipes(line, commands);
        if(ncmd == 1){
            char *argv[MAX_ARGS];
            parse_args(commands[0], argv);
            if(internal(argv)) continue;
            if(fork() == 0){ execvp(argv[0], argv); perror("execvp"); exit(1);}
            wait(NULL);
        } else execute_pipeline(commands, ncmd);
    }
    return 0;
}
