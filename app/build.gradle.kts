plugins {
    id("com.android.application")
}

// Version rule (docs/versioning.md): the milestone lives in /VERSION, CI
// appends the short commit to versionName and derives versionCode from the
// workflow run number. A local build keeps the plain milestone string.
val versionBase: String = System.getenv("STRATA_VERSION_NAME")
    ?: rootProject.file("VERSION").let { if (it.exists()) it.readText().trim() else "0.0.0-dev" }
val versionNumber: Int = System.getenv("STRATA_VERSION_CODE")?.toIntOrNull() ?: 1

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

    buildTypes {
        debug {
            isMinifyEnabled = false
        }
        release {
            isMinifyEnabled = false
            isJniDebuggable = true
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
