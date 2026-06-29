#pragma once
#include "Print.h"

namespace arduino {

class Printable {
public:
    virtual ~Printable() = default;
    virtual size_t printTo(Print &p) const = 0;
};

} // namespace arduino
