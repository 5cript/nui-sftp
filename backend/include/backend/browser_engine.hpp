#pragma once

#include <string>

/**
 * @brief Name and version of the browser engine that renders the page, read at runtime.
 *
 * For example "Chromium 158.0.8127.108 (CEF 158.0.7)", "WebKitGTK 2.50.1" or "WebView2 141.0.3537.71".
 */
std::string browserEngineDescription();
