// VaporVisor - true stereo convolution reverb
// Copyright (C) 2026 chmaha, GPL-3.0-or-later

#pragma once

namespace visor
{
inline constexpr float kMinDecay = 0.02f, kMaxDecay = 30.0f;
inline constexpr float kVlfOffDb = -21.0f, kVlfMaxDb = 10.0f;
inline constexpr int kNumEarlyPatterns = 32;
}
