// Copyright 2026 Azahar Emulator Project
// Licensed under GPLv3 or any later version

#pragma once

// Named sections for Perfetto/systrace. They stay compiled in so that release builds can be
// profiled in the field, and cost a single tracing-enabled check until a capture is started.
#ifdef __ANDROID__
#include <android/trace.h>

namespace Common {
class HandheldTrace final {
public:
    explicit HandheldTrace(const char* label) : active{ATrace_isEnabled()} {
        if (active) {
            ATrace_beginSection(label);
        }
    }
    ~HandheldTrace() {
        if (active) {
            ATrace_endSection();
        }
    }
    HandheldTrace(const HandheldTrace&) = delete;
    HandheldTrace& operator=(const HandheldTrace&) = delete;

private:
    const bool active;
};
} // namespace Common
#define HANDHELD_SCOPE(label)                                                                      \
    Common::HandheldTrace handheld_trace_scope {                                                   \
        label                                                                                      \
    }
#define HANDHELD_COUNTER(label, value) ATrace_setCounter(label, value)
#else
#define HANDHELD_SCOPE(label) ((void)0)
#define HANDHELD_COUNTER(label, value) ((void)0)
#endif
