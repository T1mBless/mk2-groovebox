plugins {
    alias(libs.plugins.android.application)
    // AGP 9 incluye Kotlin integrado: no hace falta el plugin kotlin-android. El plugin del
    // compilador de Compose fija la versión de Kotlin (libs.versions.toml: kotlin).
    alias(libs.plugins.kotlin.compose)
}

android {
    namespace = "dev.mk2.groovebox"
    compileSdk = 37
    ndkVersion = "30.0.16248370"

    defaultConfig {
        applicationId = "dev.mk2.groovebox"
        minSdk = 29 // AMidi
        targetSdk = 35
        versionCode = 2
        versionName = "0.2.0"

        ndk { abiFilters += "arm64-v8a" }
        externalNativeBuild {
            cmake {
                // Un único libmk2jni.so con la STL estática (sin libc++_shared.so aparte).
                arguments += listOf("-DANDROID_STL=c++_static")
                cppFlags += "-std=c++17"
            }
        }
    }

    externalNativeBuild {
        cmake {
            path = file("src/main/cpp/CMakeLists.txt")
            version = "4.1.2"
        }
    }

    buildTypes {
        debug {
            // El APK de depuración es el que se instala en la tablet: el motor de audio (FX, reverb,
            // cadenas) debe ir optimizado igual; con -O0 consumía ~8 veces más CPU.
            externalNativeBuild { cmake { arguments += listOf("-DCMAKE_BUILD_TYPE=RelWithDebInfo") } }
        }
        release {
            // APK que se publica: no depurable, núcleo nativo en Release y sin minify (JNI y Compose).
            // Firmado con la clave de depuración de este equipo para que actualice la instalación
            // existente sin borrar sus proyectos.
            isDebuggable = false
            isMinifyEnabled = false
            signingConfig = signingConfigs.getByName("debug")
            externalNativeBuild { cmake { arguments += listOf("-DCMAKE_BUILD_TYPE=Release") } }
        }
    }

    compileOptions {
        sourceCompatibility = JavaVersion.VERSION_17
        targetCompatibility = JavaVersion.VERSION_17
    }

    buildFeatures {
        compose = true
    }
}

dependencies {
    implementation(libs.androidx.core.ktx)
    implementation(libs.androidx.activity.compose)
    implementation(libs.androidx.lifecycle.runtime.compose)
    implementation(platform(libs.androidx.compose.bom))
    implementation(libs.androidx.compose.ui)
    implementation(libs.androidx.compose.foundation)
    implementation(libs.androidx.compose.material3)
    implementation(libs.androidx.compose.ui.tooling.preview)
    debugImplementation(libs.androidx.compose.ui.tooling)
}
