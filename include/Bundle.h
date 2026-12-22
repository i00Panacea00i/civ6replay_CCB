#pragma once

// Single-file distribution : the runtime assets (font, image, shader and the
// default preset) are embedded in the executable and unpacked on first launch.
// Returns false only when the embedded payload exists but cannot be read.
bool PrepareBundleAssets();
