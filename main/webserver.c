#include "webserver.h"
#include <esp_http_server.h>
#include "api.h"
#include "embed.h"

static httpd_handle_t server = NULL;

////////////////////////////////////////////////////////////////////////////////
/// Internal

#define DECLARE_EMBED_HANDLER(NAME, URI, CT) \
    esp_err_t get_##NAME(httpd_req_t *req) { \
        httpd_resp_set_type(req, CT); \
        return httpd_resp_send(req, embed_##NAME, embed_##NAME##_end - embed_##NAME); \
    } \
    static const httpd_uri_t route_get_##NAME = { .uri = (URI), .method = HTTP_GET, .handler = get_##NAME }

////////////////////////////////////////////////////////////////////////////////
/// Handlers

DECLARE_EMBED_HANDLER(jquery_js, "/jquery.js", "text/javascript");
DECLARE_EMBED_HANDLER(styles_css, "/styles.css", "text/css");
DECLARE_EMBED_HANDLER(index_html, "/index.html", "text/html");
DECLARE_EMBED_HANDLER(favicon_svg, "/favicon.svg", "image/svg+xml");
DECLARE_EMBED_HANDLER(favicon_ico, "/favicon.ico", "image/x-icon");
static const httpd_uri_t route_get_root = { .uri = "/", .method = HTTP_GET, .handler = get_index_html };

////////////////////////////////////////////////////////////////////////////////
/// Init

static esp_err_t init()
{
    // API handlers
    CHECK(api_init(server));

    // Static file handlers
    CHECK(httpd_register_uri_handler(server, &route_get_jquery_js));
    CHECK(httpd_register_uri_handler(server, &route_get_styles_css));
    CHECK(httpd_register_uri_handler(server, &route_get_index_html));
    CHECK(httpd_register_uri_handler(server, &route_get_root));
    CHECK(httpd_register_uri_handler(server, &route_get_favicon_svg));
    CHECK(httpd_register_uri_handler(server, &route_get_favicon_ico));

    return ESP_OK;
}

////////////////////////////////////////////////////////////////////////////////
/// Public

esp_err_t webserver_restart()
{
    if (server)
    {
        ESP_LOGI(TAG, "HTTPD started, trying to stop...");
        httpd_stop(server);
        // httpd_stop() frees the handle, keeping it would leave a dangling pointer
        server = NULL;
    }

    httpd_config_t config = HTTPD_DEFAULT_CONFIG();
    //config.uri_match_fn = httpd_uri_match_wildcard;
    config.max_uri_handlers = 100;
    config.stack_size = HTTPD_STACK_SIZE;
    config.lru_purge_enable = true;

    // start into a local variable, so a failed start cannot leave a stale handle
    httpd_handle_t handle = NULL;
    esp_err_t res = httpd_start(&handle, &config);
    if (res != ESP_OK)
    {
        ESP_LOGE(TAG, "Could not start HTTPD: %s", esp_err_to_name(res));
        return res;
    }
    server = handle;

    res = init();
    if (res != ESP_OK)
    {
        ESP_LOGE(TAG, "Could not register HTTPD handlers: %s", esp_err_to_name(res));
        httpd_stop(server);
        server = NULL;

        return res;
    }

    ESP_LOGI(TAG, "HTTPD started on port %d, free mem: %lu bytes", config.server_port, esp_get_free_heap_size());

    return ESP_OK;
}
