#pragma once
#include <Arduino.h>
#if __has_include("config.h")
#include "config.h"
#else
#warning "include/config.h not found: building with the placeholders in config.example.h"
#include "config.example.h"
#endif
