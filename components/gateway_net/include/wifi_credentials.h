#ifndef WIFI_CREDENTIALS_H
#define WIFI_CREDENTIALS_H

/*
 * Tracked wrapper with safe defaults.
 * Real credentials should be placed into:
 *   components/gateway_net/include/wifi_credentials_local.h
 * (this file is gitignored).
 */

#if __has_include("wifi_credentials_local.h")
#include "wifi_credentials_local.h"
#endif

#define WIFI_SSID_PLACEHOLDER "YOUR_SSID_HERE"

#ifndef MY_WIFI_SSID
#define MY_WIFI_SSID WIFI_SSID_PLACEHOLDER
#endif

#ifndef MY_WIFI_PASSWORD
#define MY_WIFI_PASSWORD "YOUR_PASSWORD_HERE"
#endif

#endif
