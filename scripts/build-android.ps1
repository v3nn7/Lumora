<#
.SYNOPSIS
Builds the unified Lumora Android APK (Hub + Editor + Player) for arm64-v8a using Qt 6 for Android and Android NDK.

.DESCRIPTION
Requires environment variables:
  ANDROID_SDK_ROOT   - path to Android SDK
  ANDROID_NDK_HOME   - path to Android NDK (r26+)
  QT_ANDROID_ROOT    - path to Qt 6.8+ android_arm64_v8a installation
  QT_HOST_PATH       - path to host Qt 6.8+ installation (for moc/rcc/androiddeployqt)
#>
param(
    [string]$Preset = "android-arm64-release"
)
$ErrorActionPreference = "Stop"

foreach ($var in @("ANDROID_SDK_ROOT", "ANDROID_NDK_HOME", "QT_ANDROID_ROOT", "QT_HOST_PATH")) {
    if (-not (Test-Path env:$var)) {
        throw "Missing environment variable $var. Set ANDROID_SDK_ROOT, ANDROID_NDK_HOME, QT_ANDROID_ROOT, and QT_HOST_PATH."
    }
}

cmake --preset $Preset `
    -DCMAKE_PREFIX_PATH="$env:QT_ANDROID_ROOT" `
    -DQT_HOST_PATH="$env:QT_HOST_PATH" `
    -DANDROID_SDK_ROOT="$env:ANDROID_SDK_ROOT"

cmake --build --preset $Preset
Write-Host "APK generated under build/$Preset/application/android-build/build/outputs/apk/"
