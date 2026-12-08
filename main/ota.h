#ifndef EVLAMP_OTA_H_
#define EVLAMP_OTA_H_

#include "common.h"
#include <esp_http_server.h>

// Streams the body of a POST request into the inactive OTA partition, checks
// that the image belongs to this chip and this application, and switches the
// boot partition to it. The response must be sent by the caller; the device
// restarts a couple of seconds after a successful upload.
esp_err_t ota_upload(httpd_req_t *req, const char **msg);

// True when the bootloader has a second application slot to update
bool ota_supported(void);

#endif /* EVLAMP_OTA_H_ */
