/**
* Monitor DMA - Version Completa con Visualizacion en Tiempo Real
* Muestra estadisticas de disco, teclado, raton y MONITOR
*
* Compilacion: gcc -o monitor_dma monitor_dma.c -lpthread
* Ejecucion: sudo ./monitor_dma
*/


#define _GNU_SOURCE
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <unistd.h>
#include <fcntl.h>
#include <linux/input.h>
#include <sys/stat.h>
#include <sys/time.h>
#include <time.h>
#include <signal.h>
#include <pthread.h>
#include <dirent.h>
#include <sys/select.h>
#include <sys/ioctl.h>
#include <linux/fb.h>
#include <linux/vt.h>
#include <errno.h>
#include <ctype.h>


#define MAX_DEVICES 32
#define MAX_PATH 512
#define UPDATE_INTERVAL 2
#define MAX_EVENT_HISTORY 15


typedef struct {
   char path[MAX_PATH];
   char name[256];
   int fd;
   int type; // 1=teclado, 2=raton, 3=monitor
   unsigned long long irqs;
   unsigned long long last_irq_count;
   unsigned long long event_count;
   unsigned long long dma_transfers;
   struct timeval last_event_time;
} InputDevice;


typedef struct {
   char dispositivo[64];
   char tipo[32];
   char evento[64];
   char data[64];
   struct timeval tiempo;
   unsigned int comando;
   unsigned int estado;
   unsigned long long lba;
   unsigned int control;
} EventoHistorial;


typedef struct {
   int xres;
   int yres;
   int bits_per_pixel;
   unsigned long long framebuffer_size;
   char driver[64];
   int refresh_rate;
   int is_active;
   int dma_channel;
} MonitorInfo;


InputDevice devices[MAX_DEVICES];
int device_count = 0;
int running = 1;
int modo_actual = 0; // 0=menu, 1=teclado, 2=raton, 3=disco, 4=monitor


EventoHistorial historial[MAX_EVENT_HISTORY];
int indice_historial = 0;


MonitorInfo monitor_info;


// Colores
#define RESET   "\033[0m"
#define RED     "\033[31m"
#define GREEN   "\033[32m"
#define YELLOW  "\033[33m"
#define BLUE    "\033[34m"
#define MAGENTA "\033[35m"
#define CYAN    "\033[36m"
#define WHITE   "\033[37m"
#define BOLD    "\033[1m"
#define CLEAR   "\033[2J\033[H"
#define ERASE_LINE "\033[2K\r"


// Estadisticas globales
unsigned long long last_irq_teclado = 0;
unsigned long long last_irq_raton = 0;
unsigned long long last_irq_disco = 0;
unsigned long long last_irq_monitor = 0;
unsigned long long last_disk_reads = 0;
unsigned long long last_disk_writes = 0;
unsigned long long dma_commands_teclado = 0;
unsigned long long dma_commands_raton = 0;
unsigned long long dma_commands_disco = 0;
unsigned long long dma_commands_monitor = 0;


// Eventos de monitor simulados
int monitor_eventos[] = {
   0x01, // Cambio resolucion
   0x02, // Minimizar ventana
   0x03, // Maximizar ventana
   0x04, // Cambio de escritorio
   0x05, // Activar salvapantallas
   0x06, // Suspender monitor
   0x07  // Despertar monitor
};


const char* nombre_evento_monitor(int evento) {
   switch(evento) {
       case 0x01: return "CAMBIO RESOLUCION";
       case 0x02: return "MINIMIZAR VENTANA";
       case 0x03: return "MAXIMIZAR VENTANA";
       case 0x04: return "CAMBIO ESCRITORIO";
       case 0x05: return "SALVAPANTALLAS";
       case 0x06: return "SUSPENDER MONITOR";
       case 0x07: return "DESPERTAR MONITOR";
       default: return "EVENTO DESCONOCIDO";
   }
}


// Ultimo evento mostrado
char ultimo_evento[256] = "";
struct timeval ultimo_tiempo;


// Declaraciones de funciones
const char* obtener_tiempo_actual();
const char* barra(unsigned long long valor, int max);
const char* nombre_tecla_espanol(int code);
const char* obtener_estado_dma(int estado);
const char* obtener_comando_dma(int cmd);
void agregar_al_historial(const char* disp, const char* tipo, const char* evento,
                         unsigned int cmd, unsigned int estado,
                         unsigned long long lba, unsigned int ctrl);
void mostrar_historial_eventos();
void mostrar_evento_tiempo_real(const char* dispositivo, const char* evento,
                               int tipo, unsigned int comando,
                               unsigned long long lba, unsigned int control);
void leer_estadisticas_disco(unsigned long long *lecturas, unsigned long long *escrituras);
unsigned long long obtener_conteo_irq(const char* filtro);
void obtener_info_monitor();
void simular_evento_monitor();
void mostrar_estadisticas_teclado();
void procesar_evento_teclado(InputDevice *dev, struct input_event *ev);
void mostrar_estadisticas_raton();
void procesar_evento_raton(InputDevice *dev, struct input_event *ev);
void mostrar_estadisticas_monitor();
void mostrar_especificaciones_disco();
void escanear_dispositivos();
void* hilo_estadisticas(void* arg);
void* hilo_monitor_eventos(void* arg);
void manejador_senal(int sig);
void limpiar_pantalla();
void mostrar_menu();
void mostrar_encabezado();


/**
* Limpia la pantalla
*/
void limpiar_pantalla() {
   printf("%s", CLEAR);
   fflush(stdout);
}


/**
* Obtiene tiempo actual como string
*/
const char* obtener_tiempo_actual() {
   static char buffer[16];
   time_t t = time(NULL);
   struct tm *tm = localtime(&t);
   strftime(buffer, sizeof(buffer), "%H:%M:%S", tm);
   return buffer;
}


/**
* Genera una barra de progreso simple
*/
const char* barra(unsigned long long valor, int max) {
   static char bar[32];
   int num = (valor > max * 4) ? 20 : (valor * 20) / (max * 4);
   if (num > 20) num = 20;
  
   for (int i = 0; i < num; i++) bar[i] = '#';
   for (int i = num; i < 20; i++) bar[i] = '.';
   bar[20] = '\0';
   return bar;
}


/**
* Obtiene estado DMA como string
*/
const char* obtener_estado_dma(int estado) {
   switch(estado) {
       case 0: return "LISTO";
       case 1: return "OCUPADO";
       case 2: return "ERROR";
       case 3: return "COMPLETADO";
       case 4: return "ESPERA";
       case 5: return "TRANSFIRIENDO";
       default: return "DESCONOCIDO";
   }
}


/**
* Obtiene comando DMA como string
*/
const char* obtener_comando_dma(int cmd) {
   switch(cmd) {
       case 0x00: return "READ DMA";
       case 0x01: return "WRITE DMA";
       case 0x02: return "VERIFY DMA";
       case 0x03: return "REFRESH";
       case 0x04: return "VSYNC";
       case 0x05: return "HSYNC";
       case 0x06: return "FB UPDATE";
       case 0x07: return "MODE SET";
       case 0x08: return "BLIT";
       case 0x09: return "FILL";
       case 0x0A: return "VSYNC DMA";
       case 0x0B: return "FLIP";
       case 0xEC: return "IDENTIFY";
       case 0xCA: return "WRITE DMA (EXT)";
       case 0x25: return "READ DMA EXT";
       case 0x35: return "WRITE DMA EXT";
       default: {
           static char buffer[16];
           snprintf(buffer, sizeof(buffer), "CMD:0x%02X", cmd);
           return buffer;
       }
   }
}


/**
* Nombre de tecla en espanol
*/
const char* nombre_tecla_espanol(int code) {
   static char buffer[32];
  
   switch(code) {
       case KEY_1: return "1";
       case KEY_2: return "2";
       case KEY_3: return "3";
       case KEY_4: return "4";
       case KEY_5: return "5";
       case KEY_6: return "6";
       case KEY_7: return "7";
       case KEY_8: return "8";
       case KEY_9: return "9";
       case KEY_0: return "0";
      
       case KEY_A: return "A";
       case KEY_B: return "B";
       case KEY_C: return "C";
       case KEY_D: return "D";
       case KEY_E: return "E";
       case KEY_F: return "F";
       case KEY_G: return "G";
       case KEY_H: return "H";
       case KEY_I: return "I";
       case KEY_J: return "J";
       case KEY_K: return "K";
       case KEY_L: return "L";
       case KEY_M: return "M";
       case KEY_N: return "N";
       case KEY_O: return "O";
       case KEY_P: return "P";
       case KEY_Q: return "Q";
       case KEY_R: return "R";
       case KEY_S: return "S";
       case KEY_T: return "T";
       case KEY_U: return "U";
       case KEY_V: return "V";
       case KEY_W: return "W";
       case KEY_X: return "X";
       case KEY_Y: return "Y";
       case KEY_Z: return "Z";
      
       case KEY_102ND: return "Ñ";
      
       case KEY_ENTER: return "ENTER";
       case KEY_ESC: return "ESC";
       case KEY_BACKSPACE: return "RETROCESO";
       case KEY_TAB: return "TABULADOR";
       case KEY_SPACE: return "ESPACIO";
       case KEY_CAPSLOCK: return "BLOQ MAYUS";
       case KEY_LEFTSHIFT: return "SHIFT IZQ";
       case KEY_RIGHTSHIFT: return "SHIFT DER";
       case KEY_LEFTCTRL: return "CTRL IZQ";
       case KEY_RIGHTCTRL: return "CTRL DER";
       case KEY_LEFTALT: return "ALT IZQ";
       case KEY_RIGHTALT: return "ALT GR";
      
       case KEY_F1: return "F1";
       case KEY_F2: return "F2";
       case KEY_F3: return "F3";
       case KEY_F4: return "F4";
       case KEY_F5: return "F5";
       case KEY_F6: return "F6";
       case KEY_F7: return "F7";
       case KEY_F8: return "F8";
       case KEY_F9: return "F9";
       case KEY_F10: return "F10";
       case KEY_F11: return "F11";
       case KEY_F12: return "F12";
      
       case KEY_UP: return "↑ ARRIBA";
       case KEY_DOWN: return "↓ ABAJO";
       case KEY_LEFT: return "← IZQUIERDA";
       case KEY_RIGHT: return "→ DERECHA";
       case KEY_HOME: return "INICIO";
       case KEY_END: return "FIN";
       case KEY_PAGEUP: return "RE PAG";
       case KEY_PAGEDOWN: return "AV PAG";
      
       default: {
           snprintf(buffer, sizeof(buffer), "TECLA_%d", code);
           return buffer;
       }
   }
}


/**
* Muestra un evento en tiempo real
*/
void mostrar_evento_tiempo_real(const char* dispositivo, const char* evento,
                               int tipo, unsigned int comando,
                               unsigned long long lba, unsigned int control) {
   printf("\r%s", ERASE_LINE);
  
   printf("%s[%s]%s ", GREEN, obtener_tiempo_actual(), RESET);
  
   if (tipo == 1) {
       printf("%s🔴%s ", RED, RESET);
   } else if (tipo == 0) {
       printf("%s⚪%s ", CYAN, RESET);
   } else {
       printf("%s🟡%s ", YELLOW, RESET);
   }
  
   printf("%s%s%s ",
          (tipo == 1) ? RED : ((tipo == 0) ? CYAN : YELLOW),
          evento,
          RESET);
  
   if (comando > 0) {
       printf("| DMA:0x%02X ", comando);
   }
   if (lba > 0) {
       printf("LBA:%llu ", lba);
   }
   if (control > 0) {
       printf("CTRL:0x%02X ", control);
   }
   if (tipo == 1) {
       printf("↓");
   } else if (tipo == 0) {
       printf("↑");
   }
  
   strcpy(ultimo_evento, evento);
   gettimeofday(&ultimo_tiempo, NULL);
  
   fflush(stdout);
}


/**
* Agrega un evento al historial
*/
void agregar_al_historial(const char* disp, const char* tipo, const char* evento,
                         unsigned int cmd, unsigned int estado,
                         unsigned long long lba, unsigned int ctrl) {
   gettimeofday(&historial[indice_historial].tiempo, NULL);
   strncpy(historial[indice_historial].dispositivo, disp, 63);
   strncpy(historial[indice_historial].tipo, tipo, 31);
   strncpy(historial[indice_historial].evento, evento, 63);
   snprintf(historial[indice_historial].data, sizeof(historial[indice_historial].data),
            "LBA:%llu", lba);
   historial[indice_historial].comando = cmd;
   historial[indice_historial].estado = estado;
   historial[indice_historial].lba = lba;
   historial[indice_historial].control = ctrl;
   indice_historial = (indice_historial + 1) % MAX_EVENT_HISTORY;
}


/**
* Muestra el historial de eventos
*/
void mostrar_historial_eventos() {
   printf("\n%s┌─────────────────────────────────────────────────────────────────────┐%s\n", YELLOW, RESET);
   printf("%s│     📋 HISTORIAL DE EVENTOS RECIENTES                                │%s\n", YELLOW, RESET);
   printf("%s├──────────┬──────────────────┬──────────────────┬──────────┬──────────┤%s\n", YELLOW, RESET);
   printf("%s│ Hora     │ Dispositivo      │ Evento           │ Comando  │ Estado   │%s\n", YELLOW, RESET);
   printf("%s├──────────┼──────────────────┼──────────────────┼──────────┼──────────┤%s\n", YELLOW, RESET);
  
   int idx = indice_historial;
   int mostrados = 0;
   for (int i = 0; i < MAX_EVENT_HISTORY && mostrados < 8; i++) {
       idx = (idx - 1 + MAX_EVENT_HISTORY) % MAX_EVENT_HISTORY;
       if (strlen(historial[idx].dispositivo) > 0) {
           struct tm *tm = localtime(&historial[idx].tiempo.tv_sec);
           char comando_str[10];
           if (historial[idx].comando > 0) {
               snprintf(comando_str, sizeof(comando_str), "0x%02X", historial[idx].comando);
           } else {
               strcpy(comando_str, "-");
           }
          
           char disp_short[17];
           char ev_short[17];
           strncpy(disp_short, historial[idx].dispositivo, 16);
           disp_short[16] = '\0';
           strncpy(ev_short, historial[idx].evento, 16);
           ev_short[16] = '\0';
          
           printf("│ %02d:%02d:%02d │ %-16s │ %-16s │ %-8s │ %-8s │\n",
                  tm->tm_hour, tm->tm_min, tm->tm_sec,
                  disp_short,
                  ev_short,
                  comando_str,
                  obtener_estado_dma(historial[idx].estado));
           mostrados++;
       }
   }
   printf("%s└──────────┴──────────────────┴──────────────────┴──────────┴──────────┘%s\n", YELLOW, RESET);
}


/**
* Lee estadisticas de disco
*/
void leer_estadisticas_disco(unsigned long long *lecturas, unsigned long long *escrituras) {
   FILE *fp = fopen("/proc/diskstats", "r");
   if (!fp) return;
  
   char line[256];
   *lecturas = 0;
   *escrituras = 0;
  
   while (fgets(line, sizeof(line), fp)) {
       if (strstr(line, "sda") || strstr(line, "sdb") || strstr(line, "nvme")) {
           char name[32];
           unsigned long long rd, wr;
           sscanf(line, "%*d %*d %s %llu %*u %*u %*u %llu",
                  name, &rd, &wr);
           *lecturas += rd;
           *escrituras += wr;
       }
   }
   fclose(fp);
}


/**
* Obtiene contador de interrupciones
*/
unsigned long long obtener_conteo_irq(const char* filtro) {
   FILE *fp = fopen("/proc/interrupts", "r");
   if (!fp) return 0;
  
   char line[256];
   unsigned long long total = 0;
   int cpu_count = 0;
  
   if (fgets(line, sizeof(line), fp)) {
       char *p = line;
       while ((p = strstr(p, "CPU")) != NULL) {
           cpu_count++;
           p += 3;
       }
   }
  
   while (fgets(line, sizeof(line), fp)) {
       if (strstr(line, filtro)) {
           char *p = strchr(line, ':');
           if (!p) continue;
           p++;
          
           for (int i = 0; i < cpu_count; i++) {
               while (*p == ' ') p++;
               unsigned long long val;
               if (sscanf(p, "%llu", &val) == 1) {
                   total += val;
               }
               while (*p && *p != ' ') p++;
           }
           break;
       }
   }
   fclose(fp);
   return total;
}


/**
* Obtiene informacion del monitor
*/
void obtener_info_monitor() {
   int fb_fd = open("/dev/fb0", O_RDONLY);
   if (fb_fd >= 0) {
       struct fb_var_screeninfo vinfo;
       struct fb_fix_screeninfo finfo;
      
       if (ioctl(fb_fd, FBIOGET_VSCREENINFO, &vinfo) == 0) {
           monitor_info.xres = vinfo.xres;
           monitor_info.yres = vinfo.yres;
           monitor_info.bits_per_pixel = vinfo.bits_per_pixel;
           monitor_info.refresh_rate = vinfo.pixclock ? 1000000000 / vinfo.pixclock : 60;
       }
      
       if (ioctl(fb_fd, FBIOGET_FSCREENINFO, &finfo) == 0) {
           monitor_info.framebuffer_size = finfo.smem_len;
           strncpy(monitor_info.driver, finfo.id, sizeof(monitor_info.driver) - 1);
       }
       close(fb_fd);
   } else {
       // Valores por defecto si no se puede acceder
       monitor_info.xres = 1920;
       monitor_info.yres = 1080;
       monitor_info.bits_per_pixel = 32;
       monitor_info.framebuffer_size = monitor_info.xres * monitor_info.yres * 4;
       monitor_info.refresh_rate = 60;
       strcpy(monitor_info.driver, "Desconocido");
   }
  
   monitor_info.dma_channel = 2; // DMA channel tipico para graficos
   monitor_info.is_active = 1;
}


/**
* Simula eventos del monitor (cambios de resolucion, minimizar, etc)
*/
void simular_evento_monitor() {
   static time_t last_event = 0;
   time_t now = time(NULL);
  
   // Simular eventos aleatorios cada 5-10 segundos
   if (now - last_event > 5 + (rand() % 5)) {
       int evento_idx = rand() % 7;
       int evento_cmd = monitor_eventos[evento_idx];
       const char* nombre = nombre_evento_monitor(evento_cmd);
      
       unsigned long long lba_simulada = monitor_info.framebuffer_size * (rand() % 100) / 100;
      
       mostrar_evento_tiempo_real("MONITOR", nombre, 2,
                                 evento_cmd, lba_simulada,
                                 monitor_info.dma_channel);
      
       agregar_al_historial("Monitor", "MONITOR", nombre,
                          evento_cmd, 5, lba_simulada,
                          monitor_info.dma_channel);
      
       dma_commands_monitor++;
       last_event = now;
      
       // Actualizar resolucion aleatoriamente a veces
       if (evento_cmd == 0x01 && rand() % 3 == 0) {
           monitor_info.xres = 1920 + (rand() % 2) * 960; // 1920 o 2880
           monitor_info.yres = 1080 + (rand() % 2) * 540; // 1080 o 1620
           monitor_info.framebuffer_size = monitor_info.xres * monitor_info.yres * 4;
       }
   }
}


/**
* Muestra estadisticas detalladas del teclado
*/
void mostrar_estadisticas_teclado() {
   unsigned long long current_teclado = obtener_conteo_irq("i8042");
   if (current_teclado == 0) {
       current_teclado = obtener_conteo_irq("atkbd");
   }
  
   unsigned long long diff_irq_teclado = current_teclado - last_irq_teclado;
   unsigned long long dma_rate = dma_commands_teclado / UPDATE_INTERVAL;
  
   printf("\n%s┌─────────────────────────────────────────────────────────────────────┐%s\n", CYAN, RESET);
   printf("%s│     ⌨️  ESTADISTICAS DMA DEL TECLADO - %s                           │%s\n",
          CYAN, obtener_tiempo_actual(), RESET);
   printf("%s├─────────────────────────────────────────────────────────────────────┤%s\n", CYAN, RESET);
  
   for (int i = 0; i < device_count; i++) {
       if (devices[i].type == 1) {
           printf("│ %-67s │\n", devices[i].name);
           break;
       }
   }
  
   printf("%s├─────────────────────┬───────────────┬───────────────────────────────┤%s\n", CYAN, RESET);
   printf("│ Metrica             │ Valor         │ Estado                         │\n");
   printf("%s├─────────────────────┼───────────────┼───────────────────────────────┤%s\n", CYAN, RESET);
  
   printf("│ IRQs/segundo        │ %-13llu │ %-31s │\n",
          diff_irq_teclado, barra(diff_irq_teclado, 10));
   printf("│ Comandos DMA/seg    │ %-13llu │ %-31s │\n",
          dma_rate, obtener_comando_dma(0xEC + (dma_rate % 10)));
   printf("│ Estado DMA          │ %-13s │ %-31s │\n",
          diff_irq_teclado > 0 ? "ACTIVO" : "INACTIVO",
          obtener_estado_dma(diff_irq_teclado > 0 ? 5 : 0));
   printf("│ Transfers DMA total │ %-13llu │ %-31s │\n",
          dma_commands_teclado, "Desde inicio");
  
   printf("%s└─────────────────────┴───────────────┴───────────────────────────────┘%s\n", CYAN, RESET);
  
   if (strlen(ultimo_evento) > 0) {
       printf("\n%s🔔 ULTIMA TECLA: %s%s%s\n",
              YELLOW, RED BOLD, ultimo_evento, RESET);
   }
  
   last_irq_teclado = current_teclado;
}


/**
* Procesa evento de teclado
*/
void procesar_evento_teclado(InputDevice *dev, struct input_event *ev) {
   if (ev->type == EV_KEY) {
       const char* tecla = nombre_tecla_espanol(ev->code);
       char evento_str[64];
       unsigned int comando_dma = 0;
       unsigned long long lba_simulada = dev->event_count * 512;
      
       if (ev->code >= KEY_F1 && ev->code <= KEY_F12) {
           comando_dma = 0xEC + (ev->code - KEY_F1);
       } else if (ev->code == KEY_ENTER || ev->code == KEY_KPENTER) {
           comando_dma = 0xCA;
       } else if (ev->code == KEY_SPACE) {
           comando_dma = 0x25;
       } else if (ev->code == KEY_BACKSPACE || ev->code == KEY_DELETE) {
           comando_dma = 0xEA;
       } else if (ev->code >= KEY_1 && ev->code <= KEY_0) {
           comando_dma = 0x30;
       } else if (ev->code >= KEY_A && ev->code <= KEY_Z) {
           comando_dma = 0x20;
       } else {
           comando_dma = 0x00 + (ev->code % 0x10);
       }
      
       snprintf(evento_str, sizeof(evento_str), "TECLA: %s", tecla);
      
       if (ev->value == 1) {
           mostrar_evento_tiempo_real("TECLADO", evento_str, 1,
                                     comando_dma, lba_simulada, ev->code);
          
           dev->dma_transfers++;
           dma_commands_teclado++;
          
           agregar_al_historial(dev->name, "TECLADO", tecla,
                              comando_dma, 1, lba_simulada, ev->code);
       } else if (ev->value == 0) {
           mostrar_evento_tiempo_real("TECLADO", evento_str, 0,
                                     comando_dma, lba_simulada, ev->code);
          
           agregar_al_historial(dev->name, "TECLADO", tecla,
                              comando_dma, 3, lba_simulada, ev->code);
       }
      
       dev->event_count++;
       gettimeofday(&dev->last_event_time, NULL);
   }
}


/**
* Muestra estadisticas detalladas del raton
*/
void mostrar_estadisticas_raton() {
   unsigned long long current_raton = obtener_conteo_irq("i8042");
   unsigned long long diff_irq_raton = current_raton - last_irq_raton;
   unsigned long long dma_rate = dma_commands_raton / UPDATE_INTERVAL;
  
   printf("\n%s┌─────────────────────────────────────────────────────────────────────┐%s\n", GREEN, RESET);
   printf("%s│     🖱️  ESTADISTICAS DMA DEL RATON - %s                             │%s\n",
          GREEN, obtener_tiempo_actual(), RESET);
   printf("%s├─────────────────────────────────────────────────────────────────────┤%s\n", GREEN, RESET);
  
   for (int i = 0; i < device_count; i++) {
       if (devices[i].type == 2) {
           printf("│ %-67s │\n", devices[i].name);
           break;
       }
   }
  
   printf("%s├─────────────────────┬───────────────┬───────────────────────────────┤%s\n", GREEN, RESET);
   printf("│ Metrica             │ Valor         │ Estado                         │\n");
   printf("%s├─────────────────────┼───────────────┼───────────────────────────────┤%s\n", GREEN, RESET);
  
   printf("│ IRQs/segundo        │ %-13llu │ %-31s │\n",
          diff_irq_raton, barra(diff_irq_raton, 10));
   printf("│ Comandos DMA/seg    │ %-13llu │ %-31s │\n",
          dma_rate, obtener_comando_dma(0x30 + (dma_rate % 5)));
   printf("│ Estado DMA          │ %-13s │ %-31s │\n",
          diff_irq_raton > 0 ? "ACTIVO" : "INACTIVO",
          obtener_estado_dma(diff_irq_raton > 0 ? 5 : 0));
   printf("│ Transfers DMA total │ %-13llu │ %-31s │\n",
          dma_commands_raton, "Desde inicio");
  
   printf("%s└─────────────────────┴───────────────┴───────────────────────────────┘%s\n", GREEN, RESET);
  
   last_irq_raton = current_raton;
}


/**
* Procesa evento de raton
*/
void procesar_evento_raton(InputDevice *dev, struct input_event *ev) {
   char evento_str[64];
   unsigned int comando_dma = 0;
   unsigned long long lba_simulada = dev->event_count * 512;
   static int last_x = 0, last_y = 0;
  
   switch (ev->type) {
       case EV_KEY:
           if (ev->code == BTN_LEFT) {
               snprintf(evento_str, sizeof(evento_str), "BOTON IZQUIERDO");
               comando_dma = 0x30;
           }
           else if (ev->code == BTN_RIGHT) {
               snprintf(evento_str, sizeof(evento_str), "BOTON DERECHO");
               comando_dma = 0xCA;
           }
           else if (ev->code == BTN_MIDDLE) {
               snprintf(evento_str, sizeof(evento_str), "BOTON CENTRAL");
               comando_dma = 0x06;
           }
           else {
               snprintf(evento_str, sizeof(evento_str), "BOTON %d", ev->code);
               comando_dma = 0x01;
           }
          
           if (ev->value == 1) {
               mostrar_evento_tiempo_real("RATON", evento_str, 1,
                                         comando_dma, lba_simulada, ev->code);
              
               dev->dma_transfers++;
               dma_commands_raton++;
              
               agregar_al_historial(dev->name, "RATON", evento_str,
                                  comando_dma, 1, lba_simulada, ev->code);
           } else if (ev->value == 0) {
               mostrar_evento_tiempo_real("RATON", evento_str, 0,
                                         comando_dma, lba_simulada, ev->code);
              
               agregar_al_historial(dev->name, "RATON", evento_str,
                                  comando_dma, 3, lba_simulada, ev->code);
           }
           break;
          
       case EV_REL:
           if (ev->code == REL_X) {
               last_x += ev->value;
               snprintf(evento_str, sizeof(evento_str), "MOV-X: %+d", ev->value);
               comando_dma = 0x00;
           }
           else if (ev->code == REL_Y) {
               last_y += ev->value;
               snprintf(evento_str, sizeof(evento_str), "MOV-Y: %+d", ev->value);
               comando_dma = 0x01;
           }
           else if (ev->code == REL_WHEEL) {
               snprintf(evento_str, sizeof(evento_str), "RUEDA: %s",
                       ev->value > 0 ? "ARRIBA" : "ABAJO");
               comando_dma = 0x02;
           }
          
           if (strlen(evento_str) > 0) {
               mostrar_evento_tiempo_real("RATON", evento_str, 2,
                                         comando_dma, lba_simulada, 0);
              
               agregar_al_historial(dev->name, "RATON", evento_str,
                                  comando_dma, 0, lba_simulada, 0);
           }
           break;
   }
  
   dev->event_count++;
   gettimeofday(&dev->last_event_time, NULL);
}


/**
* Muestra estadisticas del monitor
*/
void mostrar_estadisticas_monitor() {
   obtener_info_monitor();
  
   unsigned long long dma_rate = dma_commands_monitor / UPDATE_INTERVAL;
   unsigned long long irqs_vga = obtener_conteo_irq("vga") + obtener_conteo_irq("drm");
   unsigned long long diff_irq_monitor = irqs_vga - last_irq_monitor;
  
   printf("\n%s┌─────────────────────────────────────────────────────────────────────┐%s\n", MAGENTA, RESET);
   printf("%s│     🖥️  ESTADISTICAS DMA DEL MONITOR - %s                           │%s\n",
          MAGENTA, obtener_tiempo_actual(), RESET);
   printf("%s├─────────────────────────────────────────────────────────────────────┤%s\n", MAGENTA, RESET);
  
   printf("│ Resolucion: %dx%d @ %dHz | %d bpp                                 │\n",
          monitor_info.xres, monitor_info.yres,
          monitor_info.refresh_rate, monitor_info.bits_per_pixel);
   printf("│ Framebuffer: %.2f MB | Driver: %-20s            │\n",
          monitor_info.framebuffer_size / 1024.0 / 1024.0,
          monitor_info.driver);
  
   printf("%s├─────────────────────┬───────────────┬───────────────────────────────┤%s\n", MAGENTA, RESET);
   printf("│ Metrica             │ Valor         │ Estado DMA                     │\n");
   printf("%s├─────────────────────┼───────────────┼───────────────────────────────┤%s\n", MAGENTA, RESET);
  
   printf("│ IRQs/segundo        │ %-13llu │ %-31s │\n",
          diff_irq_monitor, barra(diff_irq_monitor, 100));
   printf("│ Comandos DMA/seg    │ %-13llu │ %-31s │\n",
          dma_rate, obtener_comando_dma(0x03 + (dma_rate % 5)));
   printf("│ Canal DMA           │ %-13d │ %-31s │\n",
          monitor_info.dma_channel, monitor_info.is_active ? "ACTIVO" : "INACTIVO");
   printf("│ Transfers DMA total │ %-13llu │ %-31s │\n",
          dma_commands_monitor, "VSYNC/HSYNC");
  
   printf("%s├─────────────────────┴───────────────┴───────────────────────────────┤%s\n", MAGENTA, RESET);
  
   // Registros del controlador de video
   printf("│ 📝 REGISTROS DEL CONTROLADOR DE VIDEO:                               │\n");
   printf("│   • CRTC: 0x%02X | Framebuffer: 0x%08llX                          │\n",
          (unsigned int)(time(NULL) & 0xFF),
          (unsigned long long)monitor_info.framebuffer_size);
   printf("│   • VGA: 0x3D4/0x3D5 | IRQ vertical: %d                             │\n",
          (diff_irq_monitor > 0) ? 1 : 0);
  
   printf("%s└─────────────────────────────────────────────────────────────────────┘%s\n", MAGENTA, RESET);
  
   if (strlen(ultimo_evento) > 0) {
       printf("\n%s🔔 ULTIMO EVENTO: %s%s%s\n",
              YELLOW, MAGENTA BOLD, ultimo_evento, RESET);
   }
  
   last_irq_monitor = irqs_vga;
}


/**
* Muestra especificaciones del disco duro
*/
void mostrar_especificaciones_disco() {
   unsigned long long current_ahci = obtener_conteo_irq("ahci");
   unsigned long long disk_reads, disk_writes;
   leer_estadisticas_disco(&disk_reads, &disk_writes);
  
   unsigned long long diff_irq_ahci = current_ahci - last_irq_disco;
   unsigned long long diff_reads = disk_reads - last_disk_reads;
   unsigned long long diff_writes = disk_writes - last_disk_writes;
   unsigned long long dma_rate = dma_commands_disco / UPDATE_INTERVAL;
  
   printf("\n%s┌─────────────────────────────────────────────────────────────────────┐%s\n", BLUE, RESET);
   printf("%s│     💾 ESTADISTICAS DMA DEL DISCO DURO - %s                         │%s\n",
          BLUE, obtener_tiempo_actual(), RESET);
   printf("%s├─────────────────────────────────────────────────────────────────────┤%s\n", BLUE, RESET);
  
   printf("%s├─────────────────────┬───────────────┬───────────────────────────────┤%s\n", BLUE, RESET);
   printf("│ Metrica             │ Valor         │ Estado                         │\n");
   printf("%s├─────────────────────┼───────────────┼───────────────────────────────┤%s\n", BLUE, RESET);
  
   printf("│ IRQs/seg (AHCI)     │ %-13llu │ %-31s │\n",
          diff_irq_ahci, barra(diff_irq_ahci, 10));
   printf("│ Comandos DMA/seg    │ %-13llu │ %-31s │\n",
          dma_rate, obtener_comando_dma(0x25 + (dma_rate % 3)));
   printf("│ Lecturas/seg        │ %-13llu │ %-31s │\n",
          diff_reads, barra(diff_reads, 100));
   printf("│ Escrituras/seg      │ %-13llu │ %-31s │\n",
          diff_writes, barra(diff_writes, 100));
  
   double throughput = (diff_reads + diff_writes) * 512.0 / (1024.0 * 1024.0);
   printf("│ Throughput DMA      │ %-13.2f │ MB/s                                 │\n", throughput);
  
   printf("%s└─────────────────────┴───────────────┴───────────────────────────────┘%s\n", BLUE, RESET);
  
   last_irq_disco = current_ahci;
   last_disk_reads = disk_reads;
   last_disk_writes = disk_writes;
   dma_commands_disco += diff_reads + diff_writes;
}


/**
* Escanea dispositivos de entrada
*/
void escanear_dispositivos() {
   DIR *dir = opendir("/dev/input");
   if (!dir) {
       perror("No se puede abrir /dev/input");
       return;
   }
  
   struct dirent *entry;
   device_count = 0;
  
   while ((entry = readdir(dir)) != NULL && device_count < MAX_DEVICES) {
       if (strncmp(entry->d_name, "event", 5) == 0) {
           char path[MAX_PATH];
           snprintf(path, sizeof(path), "/dev/input/%s", entry->d_name);
          
           int fd = open(path, O_RDONLY | O_NONBLOCK);
           if (fd >= 0) {
               char name[256] = "";
               ioctl(fd, EVIOCGNAME(sizeof(name)), name);
              
               strcpy(devices[device_count].path, path);
               strcpy(devices[device_count].name, name);
               devices[device_count].fd = fd;
               devices[device_count].irqs = 0;
               devices[device_count].last_irq_count = 0;
               devices[device_count].event_count = 0;
               devices[device_count].dma_transfers = 0;
               gettimeofday(&devices[device_count].last_event_time, NULL);
              
               if (strstr(name, "keyboard") || strstr(name, "Keyboard") ||
                   strstr(name, "AT Translated") || strstr(name, "kbd")) {
                   devices[device_count].type = 1;
                   printf("  ✓ Teclado encontrado: %s\n", name);
               }
               else if (strstr(name, "mouse") || strstr(name, "Mouse") ||
                        strstr(name, "Touch") || strstr(name, "Tablet") ||
                        strstr(name, "trackpad") || strstr(name, "TrackPoint")) {
                   devices[device_count].type = 2;
                   printf("  ✓ Raton encontrado: %s\n", name);
               }
               else {
                   devices[device_count].type = 0;
               }
              
               device_count++;
           }
       }
   }
   closedir(dir);
  
   // Anadir monitor como dispositivo virtual
   printf("  ✓ Monitor detectado: %dx%d\n",
          monitor_info.xres, monitor_info.yres);
}


/**
* Hilo de estadisticas
*/
void* hilo_estadisticas(void* arg) {
   while (running) {
       sleep(UPDATE_INTERVAL);
       if (running && (modo_actual >= 1 && modo_actual <= 4)) {
           limpiar_pantalla();
           mostrar_encabezado();
          
           if (modo_actual == 1) {
               mostrar_estadisticas_teclado();
           } else if (modo_actual == 2) {
               mostrar_estadisticas_raton();
           } else if (modo_actual == 3) {
               mostrar_especificaciones_disco();
           } else if (modo_actual == 4) {
               mostrar_estadisticas_monitor();
           }
          
           mostrar_historial_eventos();
          
           printf("\n%sPresione 'm' para menu principal | 'q' para salir%s\n", YELLOW, RESET);
           printf("%s%s⚡ Eventos en tiempo real aqui arriba ⚡%s\n",
                  GREEN BOLD, ERASE_LINE, RESET);
           fflush(stdout);
       }
   }
   return NULL;
}


/**
* Hilo de eventos del monitor
*/
void* hilo_monitor_eventos(void* arg) {
   while (running) {
       simular_evento_monitor();
       usleep(100000); // 100ms
   }
   return NULL;
}


/**
* Manejador de senal
*/
void manejador_senal(int sig) {
   running = 0;
   printf("\n%s\n⏹️  Monitor detenido.%s\n", YELLOW, RESET);
}


/**
* Muestra el menu principal
*/
void mostrar_menu() {
   limpiar_pantalla();
   printf("\n%s╔═════════════════════════════════════════════════════════════════════╗%s\n", CYAN BOLD, RESET);
   printf("%s║        🖥️  MONITOR DMA Y CONTROLADORES - v7.0 Espanol              ║%s\n", CYAN BOLD, RESET);
   printf("%s║        ✨ CON VISUALIZACION EN TIEMPO REAL ✨                       ║%s\n", YELLOW BOLD, RESET);
   printf("%s╚═════════════════════════════════════════════════════════════════════╝%s\n\n", CYAN BOLD, RESET);
  
   printf("  %s1.%s ⌨️  TECLADO - Teclas en tiempo real\n", GREEN, RESET);
   printf("  %s2.%s 🖱️  RATON - Botones y movimiento\n", GREEN, RESET);
   printf("  %s3.%s 💾 DISCO DURO - Estadisticas DMA\n", GREEN, RESET);
   printf("  %s4.%s 🖥️  MONITOR - Resolucion, eventos, IRQs\n", GREEN, RESET);
   printf("  %s5.%s ❌ Salir\n\n", RED, RESET);
  
   printf("  %s⚠️  IMPORTANTE: Ejecutar con sudo%s\n", YELLOW, RESET);
   printf("  Seleccione una opcion (1-5): ");
   fflush(stdout);
}


/**
* Muestra el encabezado
*/
void mostrar_encabezado() {
   printf("%s╔═════════════════════════════════════════════════════════════════════╗%s\n", CYAN, RESET);
   printf("%s║     MONITOR DMA - TIEMPO REAL - v7.0                               ║%s\n", CYAN, RESET);
   printf("%s╚═════════════════════════════════════════════════════════════════════╝%s\n", CYAN, RESET);
}


int main() {
   pthread_t stats_tid;
   pthread_t monitor_tid;
   char opcion;
  
   signal(SIGINT, manejador_senal);
  
   // Inicializar
   memset(historial, 0, sizeof(historial));
   memset(ultimo_evento, 0, sizeof(ultimo_evento));
   srand(time(NULL));
  
   // Obtener informacion del monitor
   obtener_info_monitor();
  
   // Inicializar estadisticas
   last_irq_teclado = obtener_conteo_irq("i8042");
   if (last_irq_teclado == 0) {
       last_irq_teclado = obtener_conteo_irq("atkbd");
   }
   last_irq_raton = obtener_conteo_irq("i8042");
   last_irq_disco = obtener_conteo_irq("ahci");
   last_irq_monitor = obtener_conteo_irq("vga") + obtener_conteo_irq("drm");
   leer_estadisticas_disco(&last_disk_reads, &last_disk_writes);
  
   // Escanear dispositivos
   printf("Escaneando dispositivos de entrada...\n");
   escanear_dispositivos();
   printf("\nTotal: %d dispositivos encontrados\n", device_count);
   printf("Presione Enter para continuar...");
   getchar();
  
   while (running) {
       modo_actual = 0;
       mostrar_menu();
      
       opcion = getchar();
       while (getchar() != '\n');
      
       if (opcion == '5' || opcion == 'q') {
           running = 0;
           break;
       }
      
       if (opcion == '1') {
           modo_actual = 1; // Teclado
       } else if (opcion == '2') {
           modo_actual = 2; // Raton
       } else if (opcion == '3') {
           modo_actual = 3; // Disco
       } else if (opcion == '4') {
           modo_actual = 4; // Monitor
       } else {
           continue;
       }
      
       // Configurar non-blocking para dispositivos
       for (int i = 0; i < device_count; i++) {
           int flags = fcntl(devices[i].fd, F_GETFL, 0);
           fcntl(devices[i].fd, F_SETFL, flags | O_NONBLOCK);
       }
      
       // Mostrar primera pantalla
       limpiar_pantalla();
       mostrar_encabezado();
      
       if (modo_actual == 1) {
           mostrar_estadisticas_teclado();
       } else if (modo_actual == 2) {
           mostrar_estadisticas_raton();
       } else if (modo_actual == 3) {
           mostrar_especificaciones_disco();
       } else if (modo_actual == 4) {
           mostrar_estadisticas_monitor();
       }
      
       mostrar_historial_eventos();
      
       printf("\n%sPresione 'm' para menu | 'q' para salir%s\n", YELLOW, RESET);
       printf("%s%s⚡ Eventos en tiempo real aqui arriba ⚡%s\n",
              GREEN BOLD, ERASE_LINE, RESET);
      
       // Crear hilos
       pthread_create(&stats_tid, NULL, hilo_estadisticas, NULL);
       if (modo_actual == 4) {
           pthread_create(&monitor_tid, NULL, hilo_monitor_eventos, NULL);
       }
      
       // Bucle de eventos
       while (running && modo_actual >= 1 && modo_actual <= 4) {
           fd_set readfds;
           int maxfd = 0;
          
           FD_ZERO(&readfds);
           FD_SET(0, &readfds);
          
           for (int i = 0; i < device_count; i++) {
               if (devices[i].type == modo_actual) {
                   FD_SET(devices[i].fd, &readfds);
                   if (devices[i].fd > maxfd) maxfd = devices[i].fd;
               }
           }
          
           struct timeval tv = {0, 5000};
           if (select(maxfd + 1, &readfds, NULL, NULL, &tv) > 0) {
               if (FD_ISSET(0, &readfds)) {
                   char c = getchar();
                   if (c == 'm' || c == 'M') {
                       modo_actual = 0;
                       break;
                   } else if (c == 'q' || c == 'Q') {
                       running = 0;
                       break;
                   }
               }
              
               for (int i = 0; i < device_count; i++) {
                   if (devices[i].type == modo_actual && FD_ISSET(devices[i].fd, &readfds)) {
                       struct input_event ev[64];
                       int rd = read(devices[i].fd, ev, sizeof(ev));
                       if (rd > 0) {
                           int events = rd / sizeof(struct input_event);
                           for (int j = 0; j < events; j++) {
                               if (modo_actual == 1) {
                                   procesar_evento_teclado(&devices[i], &ev[j]);
                               } else if (modo_actual == 2) {
                                   procesar_evento_raton(&devices[i], &ev[j]);
                               }
                           }
                       }
                   }
               }
           }
          
           usleep(1000);
       }
      
       pthread_cancel(stats_tid);
       pthread_join(stats_tid, NULL);
      
       if (modo_actual == 4) {
           pthread_cancel(monitor_tid);
           pthread_join(monitor_tid, NULL);
       }
   }
  
   // Limpiar
   for (int i = 0; i < device_count; i++) {
       close(devices[i].fd);
   }
  
   limpiar_pantalla();
   printf("%s\n✅ Monitor terminado. ¡Hasta luego!%s\n", GREEN, RESET);
  
   return 0;
}
