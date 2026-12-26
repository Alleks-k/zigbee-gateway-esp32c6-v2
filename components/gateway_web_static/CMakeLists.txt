idf_build_get_property(project_dir PROJECT_DIR)
set(www_dir "${project_dir}/main/web/www")

idf_component_register(
    SRCS
        "src/http_static.c"
        "src/mdns_service.c"
    INCLUDE_DIRS
        "include"
    REQUIRES
        gateway_shared_config
        esp_http_server
        mdns
    EMBED_FILES
        "${www_dir}/index.html"
        "${www_dir}/style.css"
        "${www_dir}/script.js"
)
