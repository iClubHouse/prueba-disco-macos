/*
 * Proyecto 2 - Arquitectura y Sistemas Operativos (CUC, III Cuatrimestre 2026)
 * Programa: Prueba de Manejo de Disco (versión multiplataforma)
 * Estudiante: Minor Muñoz Portuguez
 *
 * Un solo archivo que compila en: Linux (Mint, Ubuntu, Fedora), Android (Termux),
 * FreeBSD, macOS y Windows. Las diferencias entre sistemas están encerradas en
 * bloques #ifdef, así que la lógica de la prueba es exactamente la misma en todos.
 *
 * Qué hace:
 *   1. Lee el tamaño del archivo (en GB) desde config.txt o desde la línea de comandos.
 *   2. Verifica que, al crear el archivo, el disco no pase del 85% de uso.
 *   3. Crea el archivo de pruebas y mide el tiempo.
 *   4. Lee el archivo completo de forma secuencial y mide el tiempo.
 *   5. Lee el archivo de forma aleatoria (hasta leer la misma cantidad de
 *      bytes que mide el archivo) y mide el tiempo.
 *   6. Elimina el archivo y guarda los resultados en resultados.csv.
 *
 * Compilar (siempre sin optimización, -O0 o /Od):
 *   Linux / Android:  gcc -O0 -Wall -o prueba_disco prueba_disco.c    (en Termux: clang)
 *   FreeBSD / macOS:  cc  -O0 -Wall -o prueba_disco prueba_disco.c
 *   Windows (MinGW):  gcc -O0 -Wall -o prueba_disco.exe prueba_disco.c
 *   Windows (Visual Studio): cl /Od /utf-8 prueba_disco.c
 *
 * Ejecutar:
 *   ./prueba_disco        -> usa el tamaño de config.txt
 *   ./prueba_disco 8      -> usa 8 GB (ignora config.txt)
 */

/* ======================================================================
 *  Detección del sistema operativo
 * ====================================================================== */
#if defined(_WIN32)
  #define SO_NOMBRE "Windows"
  #define SO_WINDOWS 1
#elif defined(__ANDROID__)
  #define SO_NOMBRE "Android"
  #define SO_POSIX 1
#elif defined(__linux__)
  #define SO_NOMBRE "Linux"
  #define SO_POSIX 1
#elif defined(__APPLE__)
  #define SO_NOMBRE "macOS"
  #define SO_POSIX 1
#elif defined(__FreeBSD__)
  #define SO_NOMBRE "FreeBSD"
  #define SO_POSIX 1
#else
  #define SO_NOMBRE "Otro (POSIX)"
  #define SO_POSIX 1
#endif

#if defined(SO_POSIX)
  #if defined(__linux__)
    #define _GNU_SOURCE
  #endif
  #define _FILE_OFFSET_BITS 64
#endif

#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <time.h>

#if defined(SO_WINDOWS)
  #define WIN32_LEAN_AND_MEAN
  #include <windows.h>
#else
  #include <fcntl.h>
  #include <unistd.h>
  #include <sys/types.h>
  #include <sys/stat.h>
  #include <sys/statvfs.h>
  #if defined(__APPLE__) || defined(__FreeBSD__)
    #include <sys/sysctl.h>
  #endif
#endif

#define ARCHIVO_PRUEBA    "archivo_prueba.bin"
#define ARCHIVO_CONFIG    "config.txt"
#define ARCHIVO_RESULTADO "resultados.csv"
#define TAM_BLOQUE        (1024 * 1024)       /* 1 MB por lectura/escritura */
#define LIMITE_DISCO      0.85                /* nunca pasar del 85% del disco */
#define SEMILLA           12345ULL            /* misma secuencia aleatoria en todos los SO */
#define GB                (1024.0 * 1024.0 * 1024.0)

/* volatile: evita que el compilador elimine las lecturas "inútiles" */
volatile unsigned long long suma_control = 0;

/* ======================================================================
 *  Generador aleatorio propio (xorshift64)
 *  rand() es distinto en cada sistema (en Windows solo llega a 32767),
 *  así que usamos uno propio con semilla fija: todos los SO leen
 *  exactamente las mismas posiciones, en el mismo orden.
 * ====================================================================== */
static unsigned long long estado_aleatorio = SEMILLA;
static unsigned long long aleatorio(void)
{
    unsigned long long x = estado_aleatorio;
    x ^= x << 13;
    x ^= x >> 7;
    x ^= x << 17;
    estado_aleatorio = x;
    return x;
}

/* ======================================================================
 *  Capa de compatibilidad: estas funciones son lo único que cambia
 *  entre sistemas operativos.
 * ====================================================================== */

/* ---- Reloj (en segundos) ---- */
static double tiempo_actual(void)
{
#if defined(SO_WINDOWS)
    LARGE_INTEGER frec, cont;
    QueryPerformanceFrequency(&frec);
    QueryPerformanceCounter(&cont);
    return (double)cont.QuadPart / (double)frec.QuadPart;
#else
    struct timespec ts;
    clock_gettime(CLOCK_MONOTONIC, &ts);
    return ts.tv_sec + ts.tv_nsec / 1e9;
#endif
}

/* ---- Memoria RAM total (en bytes) ---- */
static double ram_total(void)
{
#if defined(SO_WINDOWS)
    MEMORYSTATUSEX m;
    m.dwLength = sizeof(m);
    GlobalMemoryStatusEx(&m);
    return (double)m.ullTotalPhys;
#elif defined(__APPLE__)
    unsigned long long mem = 0;
    size_t len = sizeof(mem);
    sysctlbyname("hw.memsize", &mem, &len, NULL, 0);
    return (double)mem;
#elif defined(__FreeBSD__)
    unsigned long mem = 0;
    size_t len = sizeof(mem);
    sysctlbyname("hw.physmem", &mem, &len, NULL, 0);
    return (double)mem;
#else
    return (double)sysconf(_SC_PHYS_PAGES) * (double)sysconf(_SC_PAGE_SIZE);
#endif
}

/* ---- Espacio del disco donde está la carpeta actual ---- */
static int info_disco(double *total, double *libre, double *usado)
{
#if defined(SO_WINDOWS)
    ULARGE_INTEGER disponible, tot, libre_total;
    if (!GetDiskFreeSpaceExA(NULL, &disponible, &tot, &libre_total)) return -1;
    *total = (double)tot.QuadPart;
    *libre = (double)disponible.QuadPart;
    *usado = (double)(tot.QuadPart - libre_total.QuadPart);
#else
    struct statvfs d;
    if (statvfs(".", &d) != 0) return -1;
    *total = (double)d.f_blocks * d.f_frsize;
    *libre = (double)d.f_bavail * d.f_frsize;
    *usado = *total - (double)d.f_bfree * d.f_frsize;
#endif
    return 0;
}

/* ---- Archivo ---- */
#if defined(SO_WINDOWS)
typedef HANDLE archivo_t;
#define ARCHIVO_INVALIDO INVALID_HANDLE_VALUE
#else
typedef int archivo_t;
#define ARCHIVO_INVALIDO (-1)
#endif

/* Abre el archivo para escribir (lo crea o lo vacía) */
static archivo_t abrir_escritura(void)
{
#if defined(SO_WINDOWS)
    return CreateFileA(ARCHIVO_PRUEBA, GENERIC_WRITE, 0, NULL, CREATE_ALWAYS,
                       FILE_ATTRIBUTE_NORMAL, NULL);
#else
    return open(ARCHIVO_PRUEBA, O_CREAT | O_WRONLY | O_TRUNC, 0644);
#endif
}

/* Abre el archivo para leer SIN usar la caché de RAM del sistema,
   para que las lecturas vayan realmente al disco. */
static archivo_t abrir_lectura(void)
{
#if defined(SO_WINDOWS)
    /* FILE_FLAG_NO_BUFFERING: Windows lee directo del disco.
       Exige que el búfer, el tamaño y la posición sean múltiplos del
       sector; 1 MB y un búfer de VirtualAlloc lo cumplen. */
    return CreateFileA(ARCHIVO_PRUEBA, GENERIC_READ, FILE_SHARE_READ, NULL, OPEN_EXISTING,
                       FILE_ATTRIBUTE_NORMAL | FILE_FLAG_NO_BUFFERING, NULL);
#else
    int fd = open(ARCHIVO_PRUEBA, O_RDONLY);
    if (fd < 0) return fd;
  #if defined(__APPLE__)
    fcntl(fd, F_NOCACHE, 1);                           /* macOS: no usar caché */
  #elif defined(POSIX_FADV_DONTNEED)
    posix_fadvise(fd, 0, 0, POSIX_FADV_DONTNEED);      /* Linux, Android, FreeBSD */
  #endif
    return fd;
#endif
}

/* Escribe un bloque completo. Devuelve 0 si salió bien. */
static int escribir_bloque(archivo_t f, const char *buf)
{
#if defined(SO_WINDOWS)
    DWORD escritos = 0;
    return (WriteFile(f, buf, TAM_BLOQUE, &escritos, NULL) && escritos == TAM_BLOQUE) ? 0 : -1;
#else
    return write(f, buf, TAM_BLOQUE) == TAM_BLOQUE ? 0 : -1;
#endif
}

/* Lee un bloque en la posición indicada. Devuelve los bytes leídos (0 = fin). */
static long long leer_en(archivo_t f, char *buf, unsigned long long posicion)
{
#if defined(SO_WINDOWS)
    OVERLAPPED ov;
    DWORD leidos = 0;
    memset(&ov, 0, sizeof(ov));
    ov.Offset = (DWORD)(posicion & 0xFFFFFFFFULL);
    ov.OffsetHigh = (DWORD)(posicion >> 32);
    if (!ReadFile(f, buf, TAM_BLOQUE, &leidos, &ov)) {
        if (GetLastError() == ERROR_HANDLE_EOF) return 0;
        return -1;
    }
    return (long long)leidos;
#else
    return (long long)pread(f, buf, TAM_BLOQUE, (off_t)posicion);
#endif
}

/* Obliga al sistema a guardar en el disco todo lo que tenga pendiente */
static void sincronizar(archivo_t f)
{
#if defined(SO_WINDOWS)
    FlushFileBuffers(f);
#else
    fsync(f);
#endif
}

/* Saca el archivo de la caché de RAM (donde el sistema lo permite) */
static void limpiar_cache(archivo_t f)
{
#if defined(SO_POSIX) && !defined(__APPLE__) && defined(POSIX_FADV_DONTNEED)
    posix_fadvise(f, 0, 0, POSIX_FADV_DONTNEED);
#else
    (void)f;   /* Windows y macOS evitan la caché al abrir para lectura */
#endif
}

static void cerrar(archivo_t f)
{
#if defined(SO_WINDOWS)
    CloseHandle(f);
#else
    close(f);
#endif
}

static int borrar_archivo(void)
{
#if defined(SO_WINDOWS)
    return DeleteFileA(ARCHIVO_PRUEBA) ? 0 : -1;
#else
    return unlink(ARCHIVO_PRUEBA);
#endif
}

/* Búfer de 1 MB alineado a página (requisito de Windows sin caché) */
static char *crear_bufer(void)
{
#if defined(SO_WINDOWS)
    return (char *)VirtualAlloc(NULL, TAM_BLOQUE, MEM_COMMIT | MEM_RESERVE, PAGE_READWRITE);
#else
    void *p = NULL;
    if (posix_memalign(&p, 4096, TAM_BLOQUE) != 0) return NULL;
    return (char *)p;
#endif
}

static void liberar_bufer(char *b)
{
#if defined(SO_WINDOWS)
    VirtualFree(b, 0, MEM_RELEASE);
#else
    free(b);
#endif
}

/* ======================================================================
 *  Programa principal: igual para todos los sistemas operativos
 * ====================================================================== */

/* Lee "tamano_gb=8" desde config.txt. Devuelve -1 si no lo encuentra. */
static double leer_config(void)
{
    FILE *f = fopen(ARCHIVO_CONFIG, "r");
    if (!f) return -1;

    char linea[256];
    double gb = -1;
    while (fgets(linea, sizeof(linea), f)) {
        if (linea[0] == '#') continue;                 /* comentarios */
        if (sscanf(linea, "tamano_gb = %lf", &gb) == 1) break;
        if (sscanf(linea, "tamano_gb=%lf", &gb) == 1) break;
    }
    fclose(f);
    return gb;
}

static void mostrar_resultado(const char *nombre, double segundos, unsigned long long bytes)
{
    double mb = bytes / (1024.0 * 1024.0);
    printf("  %-28s %10.3f s   %10.2f MB/s\n", nombre, segundos, mb / segundos);
}

/* Agrega una línea a resultados.csv (sirve para armar la tabla comparativa) */
static void guardar_csv(double ram_gb, double gb, double t_crear, double t_sec, double t_ale,
                        unsigned long long bytes)
{
    FILE *existe = fopen(ARCHIVO_RESULTADO, "r");
    int nuevo = (existe == NULL);
    if (existe) fclose(existe);

    FILE *f = fopen(ARCHIVO_RESULTADO, "a");
    if (!f) return;
    if (nuevo)
        fprintf(f, "fecha,sistema,ram_gb,archivo_gb,crear_s,crear_mbs,secuencial_s,"
                   "secuencial_mbs,aleatoria_s,aleatoria_mbs,total_s\n");

    char fecha[32];
    time_t ahora = time(NULL);
    strftime(fecha, sizeof(fecha), "%Y-%m-%d %H:%M", localtime(&ahora));
    double mb = bytes / (1024.0 * 1024.0);
    fprintf(f, "%s,%s,%.2f,%.2f,%.3f,%.2f,%.3f,%.2f,%.3f,%.2f,%.3f\n",
            fecha, SO_NOMBRE, ram_gb, gb, t_crear, mb / t_crear, t_sec, mb / t_sec,
            t_ale, mb / t_ale, t_crear + t_sec + t_ale);
    fclose(f);
}

int main(int argc, char *argv[])
{
#if defined(SO_WINDOWS)
    SetConsoleOutputCP(CP_UTF8);     /* para que se vean bien las tildes */
#endif

    /* ---------- 1. Configuración ---------- */
    double gb;
    if (argc > 1) {
        gb = atof(argv[1]);
    } else {
        gb = leer_config();
        if (gb <= 0) {
            printf("No se encontró '%s' con la línea tamano_gb=N.\n", ARCHIVO_CONFIG);
            printf("Digite el tamaño del archivo en GB: ");
            if (scanf("%lf", &gb) != 1) gb = -1;
        }
    }
    if (gb <= 0) {
        fprintf(stderr, "Tamaño inválido.\n");
        return 1;
    }

    unsigned long long tam_archivo = (unsigned long long)(gb * GB);
    tam_archivo -= tam_archivo % TAM_BLOQUE;          /* múltiplo exacto de 1 MB */
    unsigned long long total_bloques = tam_archivo / TAM_BLOQUE;

    double ram_gb = ram_total() / GB;

    double disco_total, disco_libre, disco_usado;
    if (info_disco(&disco_total, &disco_libre, &disco_usado) != 0) {
        fprintf(stderr, "No se pudo leer la información del disco.\n");
        return 1;
    }
    double uso_final = (disco_usado + tam_archivo) / disco_total;

    printf("=====================================================\n");
    printf("   PRUEBA DE MANEJO DE DISCO\n");
    printf("=====================================================\n");
    printf("  Sistema operativo:      %s\n", SO_NOMBRE);
    printf("  RAM detectada:          %.2f GB\n", ram_gb);
    printf("  Disco total:            %.2f GB\n", disco_total / GB);
    printf("  Disco libre:            %.2f GB\n", disco_libre / GB);
    printf("  Tamaño del archivo:     %.2f GB (%.1fx la RAM)\n", gb, gb / ram_gb);
    printf("  Uso del disco con el archivo: %.1f%%\n", uso_final * 100);
    printf("-----------------------------------------------------\n");

    /* Regla del enunciado: siempre dejar 15% libre */
    if (uso_final > LIMITE_DISCO) {
        fprintf(stderr, "ERROR: con este archivo el disco quedaría al %.1f%%, "
                        "y el máximo permitido es %.0f%%.\n"
                        "Use un tamaño más pequeño.\n", uso_final * 100, LIMITE_DISCO * 100);
        return 1;
    }
    if (gb <= ram_gb) {
        printf("AVISO: el archivo debería ser mayor que la RAM (ideal: el doble).\n");
    }

    char *buffer = crear_bufer();
    if (!buffer) {
        fprintf(stderr, "No se pudo reservar memoria para el búfer.\n");
        return 1;
    }

    double inicio, fin;
    double t_crear, t_secuencial, t_aleatorio;
    unsigned long long bytes = 0, bytes_aleatorio = 0;
    long long n;
    archivo_t f;

    /* ---------- 2. Crear el archivo ---------- */
    printf("Creando archivo de %.2f GB...\n", gb);
    for (int i = 0; i < TAM_BLOQUE; i++) buffer[i] = (char)(i % 256);

    f = abrir_escritura();
    if (f == ARCHIVO_INVALIDO) {
        fprintf(stderr, "No se pudo crear el archivo de prueba.\n");
        liberar_bufer(buffer);
        return 1;
    }
    inicio = tiempo_actual();
    for (unsigned long long b = 0; b < total_bloques; b++) {
        if (escribir_bloque(f, buffer) != 0) {
            fprintf(stderr, "Error escribiendo el archivo (¿disco lleno?).\n");
            cerrar(f);
            borrar_archivo();
            liberar_bufer(buffer);
            return 1;
        }
    }
    sincronizar(f);                  /* asegura que todo quedó escrito en el disco */
    fin = tiempo_actual();
    t_crear = fin - inicio;
    limpiar_cache(f);
    cerrar(f);

    /* ---------- 3. Lectura secuencial ---------- */
    printf("Lectura secuencial...\n");
    f = abrir_lectura();
    if (f == ARCHIVO_INVALIDO) {
        fprintf(stderr, "No se pudo abrir el archivo para leer.\n");
        borrar_archivo();
        liberar_bufer(buffer);
        return 1;
    }
    inicio = tiempo_actual();
    while ((n = leer_en(f, buffer, bytes)) > 0) {
        bytes += (unsigned long long)n;
        suma_control += (unsigned char)buffer[0];
    }
    fin = tiempo_actual();
    t_secuencial = fin - inicio;
    limpiar_cache(f);
    cerrar(f);

    /* ---------- 4. Lectura aleatoria ---------- */
    /* Se elige un bloque al azar, se lee, y se repite hasta que la cantidad
       leída sea igual al tamaño del archivo (puede repetir bloques). */
    printf("Lectura aleatoria...\n");
    f = abrir_lectura();
    if (f == ARCHIVO_INVALIDO) {
        fprintf(stderr, "No se pudo abrir el archivo para leer.\n");
        borrar_archivo();
        liberar_bufer(buffer);
        return 1;
    }
    inicio = tiempo_actual();
    while (bytes_aleatorio < tam_archivo) {
        unsigned long long bloque = aleatorio() % total_bloques;
        n = leer_en(f, buffer, bloque * TAM_BLOQUE);
        if (n <= 0) {
            fprintf(stderr, "Error en la lectura aleatoria.\n");
            break;
        }
        bytes_aleatorio += (unsigned long long)n;
        suma_control += (unsigned char)buffer[0];
    }
    fin = tiempo_actual();
    t_aleatorio = fin - inicio;
    cerrar(f);

    /* ---------- 5. Eliminar el archivo ---------- */
    if (borrar_archivo() == 0)
        printf("Archivo de prueba eliminado.\n");
    else
        fprintf(stderr, "No se pudo eliminar %s; bórrelo a mano.\n", ARCHIVO_PRUEBA);

    liberar_bufer(buffer);

    /* ---------- Resultados ---------- */
    printf("-----------------------------------------------------\n");
    printf("  RESULTADOS - %s (%.2f GB)\n", SO_NOMBRE, gb);
    printf("-----------------------------------------------------\n");
    mostrar_resultado("Creación del archivo:", t_crear, tam_archivo);
    mostrar_resultado("Lectura secuencial:", t_secuencial, bytes);
    mostrar_resultado("Lectura aleatoria:", t_aleatorio, bytes_aleatorio);
    printf("  Tiempo total:                %10.3f s\n", t_crear + t_secuencial + t_aleatorio);
    printf("=====================================================\n");

    guardar_csv(ram_gb, gb, t_crear, t_secuencial, t_aleatorio, tam_archivo);
    printf("Resultados guardados en %s\n", ARCHIVO_RESULTADO);

    return 0;
}
