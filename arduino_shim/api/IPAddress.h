#pragma once
#include <stdint.h>
#include <string>
#include <cstdio>

namespace arduino {

class IPAddress {
public:
    IPAddress() : _addr{0, 0, 0, 0} {}

    IPAddress(uint8_t a, uint8_t b, uint8_t c, uint8_t d)
        : _addr{a, b, c, d} {}

    explicit IPAddress(const uint8_t *addr) {
        _addr[0] = addr[0]; _addr[1] = addr[1];
        _addr[2] = addr[2]; _addr[3] = addr[3];
    }

    uint8_t  operator[](int i) const { return _addr[i]; }
    uint8_t &operator[](int i)       { return _addr[i]; }

    bool operator==(const IPAddress &o) const {
        return _addr[0]==o._addr[0] && _addr[1]==o._addr[1] &&
               _addr[2]==o._addr[2] && _addr[3]==o._addr[3];
    }
    bool operator!=(const IPAddress &o) const { return !(*this == o); }

    /* TC6_Arduino_10BASE_T1S uses toString().c_str() to feed ipaddr_aton() */
    std::string toString() const {
        char buf[16];
        snprintf(buf, sizeof(buf), "%u.%u.%u.%u",
                 _addr[0], _addr[1], _addr[2], _addr[3]);
        return std::string(buf);
    }

private:
    uint8_t _addr[4];
};

} // namespace arduino

/* Make IPAddress available in global scope (matches Arduino convention) */
using arduino::IPAddress;
