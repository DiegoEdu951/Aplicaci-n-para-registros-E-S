/**
* Monitor de Movimiento de Archivos con DMA
* Muestra en tiempo real la transferencia de archivos, procesos, interrupciones y DMA
*
* Compilación: gcc -o monitor_archivos monitor_archivos.c -lpthread -Wall
* Ejecución: sudo ./monitor_archivos
*/


#define _GNU_SOURCE
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <unistd.h>
#include <fcntl.h>
#include <sys/stat.h>
#include <sys/time.h>
#include <sys/types.h>
#include <sys/sysinfo.h>
#include <time.h>
#include <signal.h>
#include <pthread.h>
#include <dirent.h>
#include <errno.h>
#include <ctype.h>
#include <sys/select.h>


#define MAX_PATH 512
#define UPDATE_INTERVAL 1
#define MAX_HISTORY 20
#define BUFFER_SIZE (1024 * 1024) // 1MB para buffer de copia
#define TEMP_FILE_SIZE (100 * 1024 * 1024) // 100MB archivo temporal


typedef struct {
   char nombre[256];
   pid_t pid;
   unsigned long long read_bytes;
   unsigned long long write_bytes;
   unsigned long long dma_transfers;
   int activo;
} ProcesoTransferencia;


typedef struct {
   struct timeval tiempo;
   char tipo[16];
   char descripcion[256];
   unsigned long long bytes;
} EventoHistorial;


typedef struct {
   unsigned long long read_sectors;
   unsigned long long write_sectors;
   unsigned long long io_in_progress;
   unsigned long long io_ticks;
} DiskStats;


// Variables globales
int running = 1;
int modo_actual = 0;
ProcesoTransferencia procesos[10];
int num_procesos = 0;
EventoHistorial historial[MAX_HISTORY];
int indice_historial = 0;
DiskStats last_disk_stats;
DiskStats current_disk_stats;
unsigned long long last_irq_ahci = 0;
char archivo_temporal[MAX_PATH] = "/tmp/archivo_dma_test.dat";
char archivo_copia[MAX_PATH] = "/tmp/archivo_dma_copia.dat";


// Colores
#define RESET   "\033[0m"
#define RED     "\033[31m"
#define GREEN   "\033[32m"
#define YELLOW  "\033[33m"
#define CYAN    "\033[36m"
#define BOLD    "\033[1m"
#define CLEAR   "\033[2J\033[H"
#define ERASE_LINE "\033[2K\r"


// Declaraciones
const char* obtener_tiempo_actual();
const char* barra(double porcentaje);
void agregar_al_historial(const char* tipo, const char* desc, unsigned long long bytes);
void mostrar_historial();
int leer_estadisticas_disco(DiskStats *stats);
int leer_interrupciones(unsigned long long *ahci);
void escanear_procesos_io();
void mostrar_monitor_tiempo_real();
void* hilo_actualizacion(void* arg);
void crear_archivo_temporal();
void copiar_archivo_dma(const char* origen, const char* destino);
void manejador_senal(int sig);
void limpiar_pantalla();
void mostrar_menu();
void mostrar_encabezado();
int archivo_existe(const char* path);
void limpiar_buffer_stdin();


/**
* Limpia el buffer de stdin
*/
void limpiar_buffer_stdin() {
   int c;
   while ((c = getchar()) != '\n' && c != EOF);
}


/**
* Limpia la pantalla
*/
void limpiar_pantalla() {
   printf("%s", CLEAR);
   fflush(stdout);
}


/**
* Verifica si un archivo existe
*/
int archivo_existe(const char* path) {
   struct stat st;
   return (stat(path, &st) == 0);
}


/**
* Obtiene tiempo actual como string
*/
const char* obtener_tiempo_actual() {
   static char buffer[16];
   time_t t = time(NULL);
   struct tm *tm = localtime(&t);
   if (tm) {
       strftime(buffer, sizeof(buffer), "%H:%M:%S", tm);
   } else {
       snprintf(buffer, sizeof(buffer), "00:00:00");
   }
   return buffer;
}


/**
* Genera una barra de progreso
*/
const char* barra(double porcentaje) {
   static char bar[32];
   if (porcentaje > 100) porcentaje = 100;
   int num = (int)(porcentaje / 5);
   if (num > 20) num = 20;
  
   for (int i = 0; i < num; i++) bar[i] = '#';
   for (int i = num; i < 20; i++) bar[i] = '.';
   bar[20] = '\0';
   return bar;
}


/**
* Agrega evento al historial
*/
void agregar_al_historial(const char* tipo, const char* desc, unsigned long long bytes) {
   gettimeofday(&historial[indice_historial].tiempo, NULL);
   strncpy(historial[indice_historial].tipo, tipo, 15);
   historial[indice_historial].tipo[15] = '\0';
   strncpy(historial[indice_historial].descripcion, desc, 255);
   historial[indice_historial].descripcion[255] = '\0';
   historial[indice_historial].bytes = bytes;
  
   indice_historial = (indice_historial + 1) % MAX_HISTORY;
}


/**
* Muestra el historial de eventos
*/
void mostrar_historial() {
   printf("\n%s┌────────────────────────────────────────────────────────────────┐%s\n", YELLOW, RESET);
   printf("%s│     📋 HISTORIAL DE TRANSFERENCIAS                             │%s\n", YELLOW, RESET);
   printf("%s├──────────┬──────────────┬──────────────────────────┬───────────┤%s\n", YELLOW, RESET);
   printf("%s│ Hora     │ Tipo         │ Descripción              │ Bytes     │%s\n", YELLOW, RESET);
   printf("%s├──────────┼──────────────┼──────────────────────────┼───────────┤%s\n", YELLOW, RESET);
  
   int idx = indice_historial;
   int mostrados = 0;
   for (int i = 0; i < MAX_HISTORY && mostrados < 5; i++) {
       idx = (idx - 1 + MAX_HISTORY) % MAX_HISTORY;
       if (strlen(historial[idx].descripcion) > 0) {
           struct tm *tm = localtime(&historial[idx].tiempo.tv_sec);
          
           char bytes_str[16];
           if (historial[idx].bytes > 1024 * 1024) {
               snprintf(bytes_str, sizeof(bytes_str), "%.2f MB",
                       historial[idx].bytes / 1024.0 / 1024.0);
           } else if (historial[idx].bytes > 1024) {
               snprintf(bytes_str, sizeof(bytes_str), "%.2f KB",
                       historial[idx].bytes / 1024.0);
           } else {
               snprintf(bytes_str, sizeof(bytes_str), "%llu B", historial[idx].bytes);
           }
          
           printf("│ %02d:%02d:%02d │ %-12s │ %-24s │ %-9s │\n",
                  tm->tm_hour, tm->tm_min, tm->tm_sec,
                  historial[idx].tipo,
                  historial[idx].descripcion,
                  bytes_str);
           mostrados++;
       }
   }
   printf("%s└──────────┴──────────────┴──────────────────────────┴───────────┘%s\n", YELLOW, RESET);
}


/**
* Lee estadísticas del disco
*/
int leer_estadisticas_disco(DiskStats *stats) {
   FILE *fp = fopen("/proc/diskstats", "r");
   if (!fp) {
       return 0;
   }
  
   char line[512];
   memset(stats, 0, sizeof(DiskStats));
  
   while (fgets(line, sizeof(line), fp)) {
       if (strstr(line, "sda ") || strstr(line, "nvme0n1 ")) {
           char name[32];
           unsigned long long rd, wr, in_progress;
          
           int items = sscanf(line, "%*d %*d %s %llu %*u %*u %*u %llu %*u %*u %*u %llu",
                  name, &rd, &wr, &in_progress);
          
           if (items >= 3) {
               stats->read_sectors += rd;
               stats->write_sectors += wr;
               stats->io_in_progress += in_progress;
           }
       }
   }
   fclose(fp);
   return 1;
}


/**
* Lee interrupciones del disco
*/
int leer_interrupciones(unsigned long long *ahci) {
   FILE *fp = fopen("/proc/interrupts", "r");
   if (!fp) {
       *ahci = 0;
       return 0;
   }
  
   char line[256];
   *ahci = 0;
  
   while (fgets(line, sizeof(line), fp)) {
       if (strstr(line, "ahci") || strstr(line, "ata")) {
           char *p = strchr(line, ':');
           if (p) {
               p++;
               unsigned long long val;
               while (sscanf(p, "%llu", &val) == 1) {
                   *ahci += val;
                   while (*p && *p != ' ') p++;
                   while (*p == ' ') p++;
               }
           }
       }
   }
   fclose(fp);
   return 1;
}


/**
* Escanea procesos con actividad de I/O
*/
void escanear_procesos_io() {
   DIR *proc_dir = opendir("/proc");
   if (!proc_dir) return;
  
   struct dirent *entry;
   num_procesos = 0;
  
   while ((entry = readdir(proc_dir)) != NULL && num_procesos < 10) {
       if (entry->d_type == DT_DIR && isdigit(entry->d_name[0])) {
           pid_t pid = atoi(entry->d_name);
           char io_path[MAX_PATH];
           snprintf(io_path, sizeof(io_path), "/proc/%d/io", pid);
          
           FILE *io_file = fopen(io_path, "r");
           if (io_file) {
               char line[256];
               unsigned long long read_bytes = 0, write_bytes = 0;
              
               while (fgets(line, sizeof(line), io_file)) {
                   if (strstr(line, "read_bytes:")) {
                       sscanf(line, "read_bytes: %llu", &read_bytes);
                   }
                   if (strstr(line, "write_bytes:")) {
                       sscanf(line, "write_bytes: %llu", &write_bytes);
                   }
               }
               fclose(io_file);
              
               if (read_bytes > 1024 * 1024 || write_bytes > 1024 * 1024) {
                   char cmd_path[MAX_PATH];
                   snprintf(cmd_path, sizeof(cmd_path), "/proc/%d/cmdline", pid);
                  
                   FILE *cmd_file = fopen(cmd_path, "r");
                   if (cmd_file) {
                       char cmdline[256] = {0};
                       size_t n = fread(cmdline, 1, sizeof(cmdline) - 1, cmd_file);
                       fclose(cmd_file);
                      
                       for (size_t i = 0; i < n; i++) {
                           if (cmdline[i] == 0) cmdline[i] = ' ';
                       }
                      
                       ProcesoTransferencia *p = &procesos[num_procesos];
                       memset(p, 0, sizeof(ProcesoTransferencia));
                       p->pid = pid;
                       strncpy(p->nombre, cmdline, sizeof(p->nombre) - 1);
                       p->read_bytes = read_bytes;
                       p->write_bytes = write_bytes;
                       p->dma_transfers = (read_bytes + write_bytes) / 4096;
                       p->activo = 1;
                      
                       num_procesos++;
                   }
               }
           }
       }
   }
   closedir(proc_dir);
}


/**
* Crea un archivo temporal
*/
void crear_archivo_temporal() {
   printf("\n%s📦 Creando archivo temporal de %d MB...%s\n", YELLOW, TEMP_FILE_SIZE / (1024 * 1024), RESET);
  
   FILE *fp = fopen(archivo_temporal, "wb");
   if (!fp) {
       printf("%s❌ Error al crear archivo: %s%s\n", RED, strerror(errno), RESET);
       return;
   }
  
   char *buffer = malloc(BUFFER_SIZE);
   if (!buffer) {
       printf("%s❌ Error al asignar memoria%s\n", RED, RESET);
       fclose(fp);
       return;
   }
  
   for (size_t i = 0; i < BUFFER_SIZE; i++) {
       buffer[i] = rand() % 256;
   }
  
   size_t total_written = 0;
   struct timeval start, current;
   gettimeofday(&start, NULL);
  
   while (total_written < TEMP_FILE_SIZE && running) {
       size_t to_write = (TEMP_FILE_SIZE - total_written) < BUFFER_SIZE ?
                         (TEMP_FILE_SIZE - total_written) : BUFFER_SIZE;
      
       size_t written = fwrite(buffer, 1, to_write, fp);
       if (written != to_write) {
           printf("%s❌ Error de escritura%s\n", RED, RESET);
           break;
       }
      
       total_written += written;
      
       gettimeofday(&current, NULL);
       double elapsed = (current.tv_sec - start.tv_sec) +
                       (current.tv_usec - start.tv_usec) / 1000000.0;
       double speed = total_written / 1024.0 / 1024.0 / elapsed;
       double progress = (total_written * 100.0) / TEMP_FILE_SIZE;
      
       printf("\r%s%s %.1f%% [%-20s] %.2f MB/s | %d/%d MB%s",
              ERASE_LINE, GREEN, progress, barra(progress),
              speed, (int)(total_written / 1024 / 1024),
              TEMP_FILE_SIZE / (1024 * 1024), RESET);
       fflush(stdout);
   }
  
   printf("\n");
   free(buffer);
   fclose(fp);
  
   if (total_written == TEMP_FILE_SIZE) {
       printf("%s✅ Archivo creado: %s (%.2f MB)%s\n", GREEN, archivo_temporal,
              total_written / 1024.0 / 1024.0, RESET);
       agregar_al_historial("CREACIÓN", "Archivo temporal creado", total_written);
   }
}


/**
* Copia un archivo usando DMA simulado
*/
void copiar_archivo_dma(const char* origen, const char* destino) {
   printf("\n%s📋 Copiando: %s → %s%s\n", CYAN, origen, destino, RESET);
  
   int fd_origen = open(origen, O_RDONLY);
   if (fd_origen < 0) {
       printf("%s❌ Error al abrir origen: %s%s\n", RED, strerror(errno), RESET);
       return;
   }
  
   int fd_destino = open(destino, O_WRONLY | O_CREAT | O_TRUNC, 0644);
   if (fd_destino < 0) {
       printf("%s❌ Error al crear destino: %s%s\n", RED, strerror(errno), RESET);
       close(fd_origen);
       return;
   }
  
   struct stat st;
   if (fstat(fd_origen, &st) < 0) {
       printf("%s❌ Error al obtener tamaño%s\n", RED, RESET);
       close(fd_origen);
       close(fd_destino);
       return;
   }
  
   unsigned long long file_size = st.st_size;
   char *buffer = malloc(BUFFER_SIZE);
  
   if (!buffer) {
       printf("%s❌ Error al asignar buffer%s\n", RED, RESET);
       close(fd_origen);
       close(fd_destino);
       return;
   }
  
   unsigned long long total_copiado = 0;
   struct timeval start, current;
   gettimeofday(&start, NULL);
  
   unsigned long long irq_start, irq_current;
   leer_interrupciones(&irq_start);
  
   while (total_copiado < file_size && running) {
       size_t to_read = (file_size - total_copiado) < BUFFER_SIZE ?
                        (file_size - total_copiado) : BUFFER_SIZE;
      
       ssize_t bytes_read = read(fd_origen, buffer, to_read);
       if (bytes_read <= 0) break;
      
       ssize_t bytes_written = write(fd_destino, buffer, bytes_read);
       if (bytes_written != bytes_read) break;
      
       total_copiado += bytes_written;
      
       gettimeofday(&current, NULL);
       double elapsed = (current.tv_sec - start.tv_sec) +
                       (current.tv_usec - start.tv_usec) / 1000000.0;
       double speed = total_copiado / 1024.0 / 1024.0 / elapsed;
       double progress = (total_copiado * 100.0) / file_size;
      
       leer_interrupciones(&irq_current);
       unsigned long long irq_diff = irq_current - irq_start;
      
       printf("\r%s%s %.1f%% [%-20s] %.2f MB/s | IRQs: %llu | %d/%d MB%s",
              ERASE_LINE, GREEN, progress, barra(progress),
              speed, irq_diff,
              (int)(total_copiado / 1024 / 1024),
              (int)(file_size / 1024 / 1024), RESET);
       fflush(stdout);
   }
  
   printf("\n");
   free(buffer);
   close(fd_origen);
   close(fd_destino);
  
   if (total_copiado == file_size) {
       printf("%s✅ Copia completada%s\n", GREEN, RESET);
       agregar_al_historial("COPIA", "Archivo copiado", file_size);
   }
}


/**
* Muestra el monitor en tiempo real
*/
void mostrar_monitor_tiempo_real() {
   DiskStats diff_stats;
   diff_stats.read_sectors = current_disk_stats.read_sectors - last_disk_stats.read_sectors;
   diff_stats.write_sectors = current_disk_stats.write_sectors - last_disk_stats.write_sectors;
  
   unsigned long long bytes_read = diff_stats.read_sectors * 512;
   unsigned long long bytes_written = diff_stats.write_sectors * 512;
  
   unsigned long long current_ahci;
   leer_interrupciones(&current_ahci);
   unsigned long long diff_ahci = current_ahci - last_irq_ahci;
  
   double read_mb_s = bytes_read / 1024.0 / 1024.0 / UPDATE_INTERVAL;
   double write_mb_s = bytes_written / 1024.0 / 1024.0 / UPDATE_INTERVAL;
  
   printf("\n%s┌────────────────────────────────────────────────────────────────┐%s\n", CYAN, RESET);
   printf("%s│     💾 ESTADÍSTICAS DMA - %s                                 │%s\n",
          CYAN, obtener_tiempo_actual(), RESET);
   printf("%s├────────────────────────────────────────────────────────────────┤%s\n", CYAN, RESET);
  
   printf("│ Lectura:  %8.2f MB/s [%-20s]                      │\n",
          read_mb_s, barra(read_mb_s * 10));
   printf("│ Escritura: %8.2f MB/s [%-20s]                      │\n",
          write_mb_s, barra(write_mb_s * 10));
   printf("│ IRQs DMA:  %8llu                                    │\n", diff_ahci);
   printf("│ I/O activo:%8llu                                    │\n",
          current_disk_stats.io_in_progress);
  
   printf("%s└────────────────────────────────────────────────────────────────┘%s\n", CYAN, RESET);
  
   // Procesos
   printf("\n%s📊 PROCESOS ACTIVOS:%s\n", GREEN, RESET);
   if (num_procesos == 0) {
       printf("  No hay procesos con I/O significativo\n");
   } else {
       for (int i = 0; i < num_procesos; i++) {
           printf("  PID %d: %s - L:%.2f MB E:%.2f MB\n",
                  procesos[i].pid,
                  procesos[i].nombre,
                  procesos[i].read_bytes / 1024.0 / 1024.0,
                  procesos[i].write_bytes / 1024.0 / 1024.0);
       }
   }
  
   mostrar_historial();
  
   last_disk_stats = current_disk_stats;
   last_irq_ahci = current_ahci;
}


/**
* Hilo de actualización
*/
void* hilo_actualizacion(void* arg) {
   while (running) {
       sleep(UPDATE_INTERVAL);
       if (running && modo_actual == 1) {
           leer_estadisticas_disco(&current_disk_stats);
           escanear_procesos_io();
          
           limpiar_pantalla();
           mostrar_encabezado();
           mostrar_monitor_tiempo_real();
          
           printf("\n%sPresione 'm' para menú | 'c' para copiar | 'q' para salir%s\n", YELLOW, RESET);
           fflush(stdout);
       }
   }
   return NULL;
}


/**
* Manejador de señal
*/
void manejador_senal(int sig) {
   running = 0;
   printf("\n%s\n⏹️  Monitor detenido.%s\n", YELLOW, RESET);
}


/**
* Muestra el menú principal
*/
void mostrar_menu() {
   limpiar_pantalla();
   printf("\n%s╔════════════════════════════════════════════════════════╗%s\n", CYAN BOLD, RESET);
   printf("%s║     📁 MONITOR DMA DE ARCHIVOS - v1.0                 ║%s\n", CYAN BOLD, RESET);
   printf("%s╚════════════════════════════════════════════════════════╝%s\n\n", CYAN BOLD, RESET);
  
   printf("  %s1.%s 📊 MONITOR EN TIEMPO REAL\n", GREEN, RESET);
   printf("  %s2.%s 📦 CREAR ARCHIVO TEMPORAL (100 MB)\n", GREEN, RESET);
   printf("  %s3.%s 📋 COPIAR ARCHIVO CON DMA\n", GREEN, RESET);
   printf("  %s4.%s ❌ Salir\n\n", RED, RESET);
  
   if (archivo_existe(archivo_temporal)) {
       printf("  %s✅ Archivo temporal disponible%s\n", GREEN, RESET);
   }
  
   printf("\n  Seleccione una opción: ");
   fflush(stdout);
}


/**
* Muestra el encabezado
*/
void mostrar_encabezado() {
   printf("%s╔════════════════════════════════════════════════════════╗%s\n", CYAN, RESET);
   printf("%s║     MONITOR DMA DE ARCHIVOS - TIEMPO REAL             ║%s\n", CYAN, RESET);
   printf("%s╚════════════════════════════════════════════════════════╝%s\n", CYAN, RESET);
}


int main() {
   pthread_t monitor_tid;
   char opcion;
  
   signal(SIGINT, manejador_senal);
   srand(time(NULL));
  
   memset(historial, 0, sizeof(historial));
  
   if (!leer_estadisticas_disco(&last_disk_stats)) {
       printf("%s⚠️  No se puede acceder a estadísticas de disco%s\n", YELLOW, RESET);
   }
  
   leer_interrupciones(&last_irq_ahci);
  
   printf("Inicializando monitor...\n");
   printf("Presione Enter para continuar");
   limpiar_buffer_stdin();
  
   while (running) {
       modo_actual = 0;
       mostrar_menu();
      
       opcion = getchar();
       limpiar_buffer_stdin();
      
       if (opcion == '4' || opcion == 'q') {
           running = 0;
           break;
       }
      
       if (opcion == '1') {
           modo_actual = 1;
          
           limpiar_pantalla();
           mostrar_encabezado();
           leer_estadisticas_disco(&current_disk_stats);
           escanear_procesos_io();
           mostrar_monitor_tiempo_real();
          
           printf("\n%sPresione 'm' para menú | 'c' para copiar | 'q' para salir%s\n", YELLOW, RESET);