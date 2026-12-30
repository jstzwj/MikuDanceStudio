#pragma once

namespace recording_stacks {
void Install(const wchar_t* mode, const wchar_t* output);
void Start();
void Snapshot(const char* sample, bool last = false);
}
