plugins {
    id("com.android.application")
}

android {
    namespace = "top.next.strata"
    compileSdk = 34

    defaultConfig {
        applicationId = "top.next.strata"
        minSdk = 29
        targetSdk = 34
        versionCode = 1
        versionName = "0.1.0-m0"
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
