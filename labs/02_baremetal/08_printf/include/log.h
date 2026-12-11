#ifndef LOG_H
#define LOG_H
#include "kprintf.h"
#define LOG_LEVEL_ERROR 0
#define LOG_LEVEL_WARN 1
#define LOG_LEVEL_INFO 2
#define LOG_LEVEL_DEBUG 3
#ifndef LOG_LEVEL
#define LOG_LEVEL LOG_LEVEL_DEBUG
#endif
#if LOG_LEVEL >= LOG_LEVEL_ERROR
#define LOG_ERROR(...) do { \
    kprintf("[ERROR] "); \
    kprintf(__VA_ARGS__); \
    kprintf("\n"); \
} while (0)
#else
#define LOG_ERROR(...) ((void)0)
#endif
#if LOG_LEVEL >= LOG_LEVEL_WARN
#define LOG_WARN(...) do { \
    kprintf("[WARN] "); \
    kprintf(__VA_ARGS__); \
    kprintf("\n"); \
} while (0)
#else
#define LOG_WARN(...) ((void)0)
#endif
#if LOG_LEVEL >= LOG_LEVEL_INFO
#define LOG_INFO(...) do { \
    kprintf("[INFO] "); \
    kprintf(__VA_ARGS__); \
    kprintf("\n"); \
} while (0)
#else
#define LOG_INFO(...) ((void)0)
#endif
#if LOG_LEVEL >= LOG_LEVEL_DEBUG
#define LOG_DEBUG(...) do { \
    kprintf("[DEBUG] "); \
    kprintf(__VA_ARGS__); \
    kprintf("\n"); \
} while (0)
#else
#define LOG_DEBUG(...) ((void)0)
#endif
#endif
