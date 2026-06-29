#pragma once
#include <stddef.h>
#include <stdint.h>
#include <cstdio>
#include <cstring>

/* Minimal stub — printTo() overrides in MacAddress / T1SPlcaSettings /
   T1SMacSettings compile and link but are never called in this project. */
namespace arduino {

class Print {
public:
    virtual ~Print() = default;
    virtual size_t write(uint8_t)            { return 0; }
    virtual size_t write(const char *str)    { (void)str; return 0; }
};

} // namespace arduino

using arduino::Print;
