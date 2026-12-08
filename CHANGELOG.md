# Changelog

## v0.1.10
- Full profiles now also spoof the CPU hardware string, total memory, and CPU max frequency
- Custom profiles accept `cpu_hardware`, `mem_total_kb`, and `cpu_max_freq_mhz`

## v0.1.9
- WebUI: the app picker now shows the app name, package name, and icon, with search and an option to include system apps
- WebUI: apps in the target list show their name and icon too
- WebUI: the app list scrolls through every app, and toggling "Show system apps" no longer opens it

## v0.1.8
- WebUI: "Target Games" is now "Target Apps"
- WebUI: added a hint about trying Full or Minimal when an app does not work
- Added update support: root managers now notify you about new versions

## v0.1.7
- WebUI: the same app can no longer be added twice

## v0.1.6
- WebUI: author footer with Telegram link

## v0.1.5
- WebUI: profile specs viewer, removed the "Custom..." entry from the profile lists

## v0.1.4
- WebUI: simpler custom profile editor

## v0.1.3
- Device profiles for the top AnTuTu devices, each in Full and Minimal
- WebUI: custom profiles can be created, edited and deleted

## v0.1.2
- Fixed a crash caused by the module hooking itself
- Only the target app's own libraries are patched now

## v0.1.0
- Initial release
