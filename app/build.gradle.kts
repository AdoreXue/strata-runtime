plugins {
    id("com.android.application")
}

// Version rule (local doc: strata-docs/versioning.md). /VERSION holds x.y.z and
// /VERSION-PRERELEASE holds the x of the alpha.x / rc.x suffix:
//   Actions build only        -> 0.1.0-alpha.N
//   release, unless told      -> 0.1.0-rc.N
//   only when asked for it    -> 0.1.0
// CI passes the finished name in STRATA_VERSION_NAME. A local build falls back to
// the alpha channel of the same files, so a local APK is recognisable but never
// pretends to be a release.
fun versionFile(name: String, fallback: String): String =
    rootProject.file(name).let { if (it.exists()) it.readText().trim() else fallback }

val versionBase: String = System.getenv("STRATA_VERSION_NAME")
    ?: (versionFile("VERSION", "0.0.0") + "-alpha." + versionFile("VERSION-PRERELEASE", "0"))

// versionCode must strictly increase for every build that should install over the
// previous one; CI derives it from the run number.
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
