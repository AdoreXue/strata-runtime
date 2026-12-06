plugins {
    id("com.android.application")
}

// Version rule (local doc: strata-docs/versioning.md): the milestone lives in /VERSION, CI
// appends the short commit to versionName and derives versionCode from the
// workflow run number. A local build keeps the plain milestone string.
val versionBase: String = System.getenv("STRATA_VERSION_NAME")
    ?: rootProject.file("VERSION").let { if (it.exists()) it.readText().trim() else "0.0.0-dev" }
val versionNumber: Int = System.getenv("STRATA_VERSION_CODE")?.toIntOrNull() ?: 1

// A checked-in debug key. AGP otherwise uses ~/.android/debug.keystore, which
// every CI runner regenerates from scratch — so each build carries a different
// certificate and the phone rejects an install over the previous one. One fixed
// keystore keeps every build upgradable in place.
val strataKeystore = rootProject.file("app/strata-debug.keystore")

android {
    namespace = "top.next.strata"
    compileSdk = 34

    defaultConfig {
        applicationId = "top.next.strata"
        minSdk = 29
        targetSdk = 34
        versionCode = versionNumber
        versionName = versionBase
        ndk {
            abiFilters += listOf("arm64-v8a")
        }
    }

    signingConfigs {
        create("strataDebug") {
            storeFile = strataKeystore
            storePassword = System.getenv("STRATA_KEYSTORE_PASS") ?: "android"
            keyAlias = System.getenv("STRATA_KEY_ALIAS") ?: "androiddebugkey"
            keyPassword = System.getenv("STRATA_KEY_PASS") ?: "android"
        }
    }

    buildTypes {
        debug {
            isMinifyEnabled = false
            // Stable key so successive builds upgrade over each other on-device.
            signingConfig = signingConfigs.getByName("strataDebug")
        }
        release {
            isMinifyEnabled = false
            isJniDebuggable = true
            signingConfig = signingConfigs.getByName("strataDebug")
        }
    }

    compileOptions {
        sourceCompatibility = JavaVersion.VERSION_17
        targetCompatibility = JavaVersion.VERSION_17
    }

    packaging {
        jniLibs {
            // Keep libs uncompressed and page aligned so dlopen can map them
            // straight out of the APK.
            useLegacyPackaging = false
        }
    }
}
