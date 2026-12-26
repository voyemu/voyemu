# One line per class: NAME followed by argument tokens described in run.cmake.
set(A9 free-09-chinese-20260106-6.0.3)
set(NXP free-09-chinese-20221230-nxp-rc45)
set(F611 free-11-chinese-20250710-6.11.1)
set(F731 free-11-chinese-20260731-7.3.1)
set(PASSION passion-11-russian-20260403-2.1.4.80)
set(PEPS profiles/common/components/canbus/src)
set(DONGFENG com.qinggan.canbus.service.protocol.dongfeng.DongfengCanBusComponentImpl)
set(H97C com.qinggan.canbus.service.protocol.dongfeng_h97c.DongfengH97CCanBusComponentImpl)
set(CASES_qinggan09
    "SdkJavaCliClosureTest ROOT ANDROID:${A9}/system/system/framework/am.jar ANDROID:${A9}/system/system/framework/oat/arm64/am.odex ANDROID:${A9}/system/system/framework/oat/arm64/am.vdex ANDROID:${A9}/system/system/framework/bmgr.jar ANDROID:${A9}/system/system/framework/oat/arm64/bmgr.odex ANDROID:${A9}/system/system/framework/oat/arm64/bmgr.vdex ANDROID:${A9}/system/system/framework/bu.jar ANDROID:${A9}/system/system/framework/oat/arm64/bu.odex ANDROID:${A9}/system/system/framework/oat/arm64/bu.vdex ANDROID:${A9}/system/system/framework/content.jar ANDROID:${A9}/system/system/framework/oat/arm64/content.odex ANDROID:${A9}/system/system/framework/oat/arm64/content.vdex ANDROID:${A9}/system/system/framework/dpm.jar ANDROID:${A9}/system/system/framework/oat/arm64/dpm.odex ANDROID:${A9}/system/system/framework/oat/arm64/dpm.vdex ANDROID:${A9}/system/system/framework/input.jar ANDROID:${A9}/system/system/framework/oat/arm64/input.odex ANDROID:${A9}/system/system/framework/oat/arm64/input.vdex ANDROID:${A9}/system/system/framework/monkey.jar ANDROID:${A9}/system/system/framework/oat/arm64/monkey.odex ANDROID:${A9}/system/system/framework/oat/arm64/monkey.vdex ANDROID:${A9}/system/system/framework/requestsync.jar ANDROID:${A9}/system/system/framework/oat/arm64/requestsync.odex ANDROID:${A9}/system/system/framework/oat/arm64/requestsync.vdex ANDROID:${A9}/system/system/framework/sm.jar ANDROID:${A9}/system/system/framework/oat/arm64/sm.odex ANDROID:${A9}/system/system/framework/oat/arm64/sm.vdex ANDROID:${A9}/system/system/framework/svc.jar ANDROID:${A9}/system/system/framework/oat/arm64/svc.odex ANDROID:${A9}/system/system/framework/oat/arm64/svc.vdex ANDROID:${A9}/system/system/framework/uiautomator.jar ANDROID:${A9}/system/system/framework/oat/arm64/uiautomator.odex ANDROID:${A9}/system/system/framework/oat/arm64/uiautomator.vdex ANDROID:${A9}/system/system/framework/android.test.runner.jar ANDROID:${A9}/system/system/framework/oat/arm64/android.test.runner.odex ANDROID:${A9}/system/system/framework/oat/arm64/android.test.runner.vdex"
    "A9NetworkNullGuardTest ROOT NEEDS:${A9}"
    "A9BacklightAbiTest ROOT NEW NEEDS:${A9}"
    "Api28PhoneCallWindowGuardTest ROOT NEW NEEDS:${A9}"
    "Api28UsbPlayerGuardTest ROOT NEW PLATFORM NEEDS:${A9}"
    "CameraRecipeDvrEntryTest ORIGINAL:${A9}/Camera.apk"
    "Qinggan09NvramPackagingTest ROOT NEW NEEDS:${A9}"
    "DriveModeStartupOemTest ROOT WORK ORIGINAL:${A9}/CanBusService-release.apk ${PEPS}/qinggan09/com/qinggan/canbus/service/PepsPowerMode.java ${DONGFENG} dongfeng ORIGINAL:${NXP}/canbus.apk profiles/${NXP}/components/canbus/src/com/qinggan/canbus/service/PepsPowerMode.java ${DONGFENG} dongfeng-nxp"
    "NxpLauncherSeatCardThreadTest ROOT NEW SOURCE:${NXP}"
    "NxpLauncherWindowThreadTest ROOT NEW SOURCE:${NXP}"
    "NxpStatusbarOverlayTest ROOT NEW SOURCE:${NXP}"
    "SystemPolicyHardwareTest ORIGINAL:${A9}/SystemPolicy-release.apk ORIGINAL:${A9}/VehicleSetting.apk ORIGINAL:${F611}/SystemPolicy-release.apk ORIGINAL:${F611}/MusicConcate.apk ORIGINAL:${F731}/SystemPolicy-release.apk ORIGINAL:${F731}/MusicConcate.apk")
set(CASES_qinggan11_prepared_apks
    "IvokaBootTest ROOT WORK ${F611} ${F731}"
    "Api30PreparedApkTest ROOT WORK ${F611} ${F731}")
set(CASES_qinggan11_611
    "Api30SystemPolicyPowerGuardTest ROOT SOURCE:${F611} SOURCE:${F731} SOURCE:${A9}"
    "AqyProviderGuardTest ROOT SOURCE:${F611} SOURCE:${F731}"
    "FrameworkLibrariesTest ROOT SOURCE:${F611}"
    "LauncherDvrRecomputedTest ROOT SOURCE:${F611} SOURCE:${F731}"
    "MediaGuardsTest ROOT SOURCE:${F611} SOURCE:${F731}"
    "MediaNotificationCrossVersionTest ROOT SOURCE:${F611} SOURCE:${F731}"
    "MediaRecipesTest ROOT SOURCE:${F611}"
    "MusicGuardsTest ROOT SOURCE:${F611} SOURCE:${F731}"
    "NetworkGuardTest ROOT SOURCE:${F611} SOURCE:${F731}"
    "PhoneProviderChainTest ROOT SOURCE:${F611} SOURCE:${F731}"
    "SettingsVoiceMuteGuardTest ROOT SOURCE:${F611} SOURCE:${F731}"
    "StrPowerGuardTest ROOT SOURCE:${F611} SOURCE:${F731}"
    "HiboardGuardChainTest ORIGINAL:${F611}/Hiboard.apk ORIGINAL:${F731}/Hiboard.apk"
    "Api30DvrFrameworkTest ROOT WORK ${F611} SOURCE:${F611}"
    "DriveModeStartupOemTest ROOT WORK ORIGINAL:${F611}/CanBusService-release.apk ${PEPS}/qinggan11/com/qinggan/canbus/service/PepsPowerMode.java ${H97C} dongfeng-h97c"
    "KeyManagerIngressChainTest ORIGINAL:${F611}/KeyManagerService.apk NEW ORIGINAL:${F731}/KeyManagerService.apk"
    "LauncherPowerGuardTest ORIGINAL:${F611}/Launcher.apk ORIGINAL:${F731}/Launcher.apk"
    "SettingsVoiceCloneBranchTest ORIGINAL:${F611}/Setting.apk ORIGINAL:${F731}/Setting.apk"
    "StockStatusBarRouteTest ANDROID:${F611}/system_ext/priv-app/SystemUI/SystemUI.apk"
    "SystemUiRoutingTest ORIGINAL:${F611}/SystemUI.apk ORIGINAL:${F731}/SystemUI.apk"
    "ThirdScreenRoutingTest ORIGINAL:${F611}/ThirdScreen.apk ORIGINAL:${F731}/ThirdScreen.apk"
    "AudioPolicyConsumerGuardTest ${F611} ORIGINAL:${F611}/framework/QGAPI.jar ORIGINAL:${F731}/framework/QGAPI.jar"
    "AudioPolicyGuardTest ${F611} ORIGINAL:${F611}/AudioPolicy-release.apk WORK ORIGINAL:${F731}/AudioPolicy-release.apk ORIGINAL:${F611}/framework/QGAPI.jar profiles/${F611}/patches/api30-audio-policy.json"
    "CameraVirtualGuardTest ${F611} ORIGINAL:${F611}/Camera.apk ORIGINAL:${F611}/Camera.apk ORIGINAL:${F731}/Camera.apk"
    "LauncherCanbusRecomputedTest ORIGINAL:${F611}/Launcher.apk ORIGINAL:${F731}/Launcher.apk"
    "WidgetBtMusicGuardTest ${F611} ORIGINAL:${F611}/Launcher.apk ORIGINAL:${F731}/Launcher.apk"
    "WidgetBtMusicSyntheticTest ROOT NEW"
    "UsbMediaGuardTest ROOT NEW ORIGINAL:${F611}/framework/QGAPI.jar ORIGINAL:${F611}/Video.apk ORIGINAL:${F611}/Gallery.apk ORIGINAL:${F731}/framework/QGAPI.jar ORIGINAL:${F731}/Video.apk ORIGINAL:${F731}/Gallery.apk ANDROID:${F611}/system/system/framework/services.jar"
    "InterguestStartupGuardTest ANDROID:${F611}/system/system/framework/services.jar"
    "Api30SystemPolicyCarLibraryTest ROOT ANDROID:${F611}/system/system/framework/framework.jar ORIGINAL:${F611}/SystemPolicy-release.apk ORIGINAL:${F611}/framework/QGAPI.jar ORIGINAL:${F611}/framework/QGMOD.jar ORIGINAL:${F611}/framework/android.car.jar ORIGINAL:${F611}/framework/framework.jar ORIGINAL:${F731}/SystemPolicy-release.apk ORIGINAL:${F731}/framework/QGAPI.jar ORIGINAL:${F731}/framework/QGMOD.jar ORIGINAL:${F731}/framework/android.car.jar ORIGINAL:${F731}/framework/framework.jar"
    "UsbServicesGraphTest ROOT PLATFORM ${F611} arm ANDROID:${F611}/system/system/framework/services.jar NEW"
    "UsbServicesGraphTest ROOT PLATFORM ${F611} x86 ANDROID_BASE:android-30-x86_64/system/system/framework/services.jar NEW"
    "OriginalNaviMatrixTest ROOT PLATFORM ${F611} arm ANDROID:${F611}/system/system/framework/framework.jar ANDROID:${F611}/system/system/framework/services.jar NEW"
    "OriginalNaviMatrixTest ROOT PLATFORM ${F611} x86 ANDROID_BASE:android-30-x86_64/system/system/framework/framework.jar ANDROID_BASE:android-30-x86_64/system/system/framework/services.jar NEW"
    "OriginalNaviVehicleGuardTest ROOT ${F611} ORIGINAL:${F611}/framework/QGAPI.jar WORK"
    "OriginalNaviOemRecipesTest ROOT PLATFORM ${F611} ORIGINAL:${F611}/framework/QGAPI.jar WORK")
set(RC13 free-11-russian-20251113-rc13.1)
set(RC1 free-11-russian-20260318-rc1)
set(CASES_media_notification
    "MediaNotificationGuardTest ROOT ${RC13} ORIGINAL:${RC13}/QGMedia.apk NEW ORIGINAL:${RC1}/QGMedia.apk"
    "MediaNotificationGuardTest ROOT ${RC1} ORIGINAL:${RC1}/QGMedia.apk NEW ORIGINAL:${RC13}/QGMedia.apk"
    "MediaNotificationGuardTest ROOT ${F611} ORIGINAL:${F611}/QGMedia.apk NEW ORIGINAL:${F731}/QGMedia.apk"
    "MediaNotificationGuardTest ROOT ${F731} ORIGINAL:${F731}/QGMedia.apk NEW ORIGINAL:${F611}/QGMedia.apk")
set(CASES_qinggan11_731
    "AudioPolicyGuardTest ${F731} ORIGINAL:${F731}/AudioPolicy-release.apk WORK ORIGINAL:${F611}/AudioPolicy-release.apk ORIGINAL:${F731}/framework/QGAPI.jar profiles/${F731}/patches/api30-audio-policy.json"
    "CanbusSeatBeltTest --oem ROOT ORIGINAL:${F731}/CanBusService-release.apk"
    "Api30AqyProviderGuardTest ROOT SOURCE:${F731}"
    "Api30FrameworkLibrariesTest ROOT SOURCE:${F731}"
    "Api30DvrFrameworkTest ROOT WORK SOURCE:${F731}"
    "Api30LauncherPowerGuardTest ROOT SOURCE:${F731}"
    "Api30NetworkNullGuardTest ROOT SOURCE:${F731}"
    "Api30StrPowerGuardTest ROOT SOURCE:${F731}"
    "Api30SystemUiRoutingTest ROOT SOURCE:${F731}"
    "MusicFullscreenGuardTest ROOT SOURCE:${F731}"
    "MusicPageGuardTest ROOT SOURCE:${F731}"
    "OemPowerCompileTest ROOT NEW SOURCE:${F731}"
    "OriginalNaviInputsDeterminismTest ROOT PLATFORM ANDROID:${F731}/system/system/framework/framework.jar ANDROID:${F731}/system/system/framework/services.jar NEW"
    "PhoneCallWindowGuardTest ROOT NEW SOURCE:${F731}"
    "HiboardRoutingTest ORIGINAL:${F731}/Hiboard.apk NEW"
    "DriveModeStartupOemTest ROOT WORK ORIGINAL:${F731}/CanBusService-release.apk ${PEPS}/qinggan11/com/qinggan/canbus/service/PepsPowerMode.java ${H97C} dongfeng-h97c"
    "HiboardStartupGuardTest ORIGINAL:${F731}/Hiboard.apk WORK"
    "KeyManagerGuardTest ORIGINAL:${F731}/KeyManagerService.apk NEW"
    "MediaNotificationGuardTest ROOT ${F731} ORIGINAL:${F731}/QGMedia.apk NEW"
    "SettingsVoiceCloneGuardTest ORIGINAL:${F731}/Setting.apk WORK"
    "StockStatusBarGuardTest ANDROID:${F731}/system_ext/priv-app/SystemUI/SystemUI.apk NEW"
    "UsbPlayerGuardTest ORIGINAL:${F731}/QGMedia.apk ROOT PLATFORM NEW"
    "AudioPolicyConsumerGuardTest ${F731} ORIGINAL:${F731}/framework/QGAPI.jar ORIGINAL:${F611}/framework/QGAPI.jar"
    "CameraVirtualGuardTest ${F731} ORIGINAL:${F731}/Camera.apk ORIGINAL:${F731}/Camera.apk ORIGINAL:${F611}/Camera.apk"
    "KeyManagerIngressGuardTest ORIGINAL:${F731}/KeyManagerService.apk NEW"
    "LauncherCanbusPinnedTest ORIGINAL:${F731}/Launcher.apk"
    "LauncherDvrPinnedTest ORIGINAL:${F731}/Launcher.apk"
    "MediaCloudManifestGuardTest ORIGINAL:${F731}/QGMedia.apk ORIGINAL:${F611}/QGMedia.apk WORK"
    "OriginalNaviVinChainTest ORIGINAL:${F731}/framework/QGAPI.jar"
    "InterguestStartupGuardTest ANDROID:${F731}/system/system/framework/services.jar"
    "SecondaryNavigationGuardTest ANDROID:${F731}/system/system/framework/services.jar NEW"
    "UsbServicesGraphTest ROOT PLATFORM ${F731} arm ANDROID:${F731}/system/system/framework/services.jar NEW"
    "UsbServicesGraphTest ROOT PLATFORM ${F731} x86 ANDROID_BASE:android-30-x86_64/system/system/framework/services.jar NEW"
    "OriginalNaviMatrixTest ROOT PLATFORM ${F731} arm ANDROID:${F731}/system/system/framework/framework.jar ANDROID:${F731}/system/system/framework/services.jar NEW"
    "OriginalNaviMatrixTest ROOT PLATFORM ${F731} x86 ANDROID_BASE:android-30-x86_64/system/system/framework/framework.jar ANDROID_BASE:android-30-x86_64/system/system/framework/services.jar NEW"
    "OriginalNaviVehicleGuardTest ROOT ${F731} ORIGINAL:${F731}/framework/QGVehicle.jar WORK"
    "OriginalNaviOemRecipesTest ROOT PLATFORM ${F731} ORIGINAL:${F731}/framework/QGAPI.jar ORIGINAL:${F731}/framework/QGVehicle.jar WORK")
set(CASES_launcher_apps
    "LauncherDvrArtifactTest ROOT WORK ${F611} ${F731}"
    "OemArm64LibrariesTest ROOT WORK ${F611} ${F731}")
# The stock suite scans installed profiles only; never mix them into an explicit fetch run.
if(NOT DEFINED ENV{VOYEMU_FETCH_ROOT} AND NOT DEFINED ENV{VOYEMU_ORIGINALS_DIR})
    list(APPEND CASES_launcher_apps "OemStockApksTest ROOT WORK")
endif()
set(CASES_passion
    "GuestChainPreflightTest ROOT WORK NEEDS:${PASSION}"
    "PassionAmbientLightGuardTest ROOT NEW NEEDS:${PASSION}"
    "PassionBluetoothRoleGuardTest ROOT NEW NEEDS:${PASSION}"
    "PassionBluetoothVolumeGuardTest ROOT NEW NEEDS:${PASSION}"
    "PassionDiagnosticsGuardTest ROOT NEW NEEDS:${PASSION}"
    "PassionDvrVirtualGuardTest ORIGINAL:${PASSION}/MonzaDVR.apk ROOT PLATFORM NEW"
    "PassionGuestNullGuardsTest ROOT NEW NEEDS:${PASSION}"
    "PassionLauncherAppsRecipeTest ROOT ORIGINAL:${PASSION}/VOYAH_SceneMode.apk ORIGINAL:${PASSION}/MonzaDVR.apk ORIGINAL:${PASSION}/LY_Gallery.apk"
    "PassionLauncherAudioGuardTest ROOT NEW NEEDS:${PASSION}"
    "PassionSidebarGuardTest ROOT NEW NEEDS:${PASSION}"
    "PassionStatusReadyGuardTest ROOT NEW NEEDS:${PASSION}"
    "PassionVehicleAnimationGuardTest ROOT NEW NEEDS:${PASSION}"
    "PassionVehicleAudioGuardTest ROOT NEW NEEDS:${PASSION}"
    "PassionVehicleBluetoothGuardTest ROOT NEW NEEDS:${PASSION}"
    "PassionMusicDayDrawableGuardTest ORIGINAL:${PASSION}/LY_Multimedia.apk NEW"
    "PassionNexusPowerGuardTest ORIGINAL:${PASSION}/MegaNexusService.apk NEW"
    "PassionPowerAdapterTest ROOT ORIGINAL:${PASSION}/framework/framework.jar PLATFORM"
    "PassionStatusBarGuardTest ANDROID:${PASSION}/system_ext/priv-app/SystemUI/SystemUI.apk NEW"
    "PassionInputApkTest ROOT ORIGINAL:${PASSION}/H53_VoyahInputMethod.apk"
    "PassionInputManagerTest ANDROID_BASE:android-30-x86_64/system/system/framework/services.jar NEW"
    "PassionDisplayPowerGuardTest ANDROID:${PASSION}/system/system/framework/services.jar NEW"
    "PassionLegacyActivityResumeTest ROOT ANDROID_BASE:android-30-x86_64/system/system/framework/services.jar NEW"
    "PassionNavigationReadyGuardTest ROOT WORK NEEDS:${PASSION}"
    "PassionStatusBarInsetsPolicyTest ROOT ANDROID:${PASSION}/system/system/framework/services.jar")
