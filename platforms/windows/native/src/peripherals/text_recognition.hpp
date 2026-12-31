#pragma once
#include <string>

#include "capture.hpp"

namespace rimes::windows::peripherals {
// Reads the text of a picture with the recogniser that belongs to Windows.
// Nothing leaves the computer. Waits for the result: worker threads only.
// Throws with an explanation when Windows has no recogniser installed.
std::string RecognizeText(const CaptureImage&);
bool TextRecognitionAvailable();
}  // namespace rimes::windows::peripherals
