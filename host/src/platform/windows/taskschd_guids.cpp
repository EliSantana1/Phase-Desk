/**
 * @file src/platform/windows/taskschd_guids.cpp
 * @brief Defines the Task Scheduler COM identifiers the host and its display helper use.
 *
 * MinGW has no Task Scheduler import library for ARM64, and both only reach the
 * Task Scheduler through CoCreateInstance, so it defines the identifiers itself.
 */
#include <initguid.h>
#include <taskschd.h>
