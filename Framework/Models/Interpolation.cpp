#include "Clip.hpp"

namespace heisenberg {

const char* toString(Interpolation value) {
    switch (value) {
    case Interpolation::Linear:
        return "linear";
    case Interpolation::Hold:
        return "hold";
    case Interpolation::Smooth:
        return "smooth";
    }
    return "linear";
}

bool interpolationFromString(const std::string& value, Interpolation& result) {
    if (value == "linear") {
        result = Interpolation::Linear;
    } else if (value == "hold") {
        result = Interpolation::Hold;
    } else if (value == "smooth") {
        result = Interpolation::Smooth;
    } else {
        return false;
    }
    return true;
}

} // namespace heisenberg
