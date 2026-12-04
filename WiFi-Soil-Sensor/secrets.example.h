// secrets.example.h
//
// Copy this file to secrets.h in the same folder and fill in your values:
//   cp secrets.example.h secrets.h
//
// secrets.h is listed in .gitignore. Never commit it.

#pragma once

// WiFi (2.4 GHz network; the ESP32-S3 can't use 5 GHz)
#define WIFI_SSID       "your-wifi-name"
#define WIFI_PASS       "your-wifi-password"

// Resend (https://resend.com)
// Create an API key with "Sending access" only.
#define RESEND_API_KEY  "re_your_api_key_here"

// Report recipient. While sending from onboarding@resend.dev,
// this must be the email address on your Resend account.
#define RECIPIENT_EMAIL "you@example.com"