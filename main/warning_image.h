#ifndef EVLAMP_WARNING_H_
#define EVLAMP_WARNING_H_

#include "common.h"
#include <rgb.h>

// A yellow triangle with a black exclamation mark, 16x16. It is shown on the
// surface while the firmware upload is running: the renderer cannot keep up
// with the HTTP server during the upload, so the animation would turn into
// garbage.
extern const rgb_t warning_icon[16 * 16];

#endif /* EVLAMP_WARNING_H_ */
