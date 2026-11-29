plugins {
    id("com.android.application")
    id("org.jetbrains.kotlin.android")
    id("org.jetbrains.kotlin.plugin.compose")
}

val evoVersion = rootProject.projectDir.resolve("../../VERSION").readText().trim()
val evoVersionMatch = requireNotNull(Regex("""^(\d+)\.(\d+)\.(\d+)(?:-dev)?$""").matchEntire(evoVersion)) {
    "VERSION must be MAJOR.MINOR.PATCH or MAJOR.MINOR.PATCH-dev"
}
val (evoMajor, evoMinor, evoPatch) = evoVersionMatch.destructured
val evoVersionCode = evoMajor.toInt() * 10_000 + evoMinor.toInt() * 100 + evoPatch.toInt()

fun externalSecret(name: String): String? = providers.gradleProperty(name).orNull
    ?: System.getenv(name)

val releaseStoreFile = externalSecret("EVO_RELEASE_STORE_FILE")
val releaseStorePassword = externalSecret("EVO_RELEASE_STORE_PASSWORD")
val releaseKeyAlias = externalSecret("EVO_RELEASE_KEY_ALIAS")
val releaseKeyPassword = externalSecret("EVO_RELEASE_KEY_PASSWORD")
val releaseSigningConfigured = listOf(
    releaseStoreFile, releaseStorePassword, releaseKeyAlias, releaseKeyPassword,
).all { !it.isNullOrBlank() }

android {
    namespace = "com.evowatch.app"
    compileSdk = 35

    defaultConfig {
        applicationId = "com.evowatch.app"
        minSdk = 26
        targetSdk = 35
        versionCode = evoVersionCode
        versionName = evoVersion
    }

    signingConfigs {
        if (releaseSigningConfigured) {
            create("externalRelease") {
                storeFile = file(requireNotNull(releaseStoreFile))
                storePassword = releaseStorePassword
                keyAlias = releaseKeyAlias
                keyPassword = releaseKeyPassword
            }
        }
    }

    buildTypes {
        release {
            isMinifyEnabled = false
            proguardFiles(getDefaultProguardFile("proguard-android-optimize.txt"), "proguard-rules.pro")
            signingConfig = signingConfigs.findByName("externalRelease")
        }
    }

    compileOptions {
        sourceCompatibility = JavaVersion.VERSION_17
        targetCompatibility = JavaVersion.VERSION_17
    }
    kotlinOptions { jvmTarget = "17" }
    buildFeatures {
        compose = true
        buildConfig = true
    }
    packaging { resources.excludes += "/META-INF/{AL2.0,LGPL2.1}" }
}

dependencies {
    val composeBom = platform("androidx.compose:compose-bom:2024.12.01")
    implementation(composeBom)
    androidTestImplementation(composeBom)
    implementation("androidx.core:core-ktx:1.15.0")
    implementation("androidx.activity:activity-compose:1.10.0")
    implementation("androidx.lifecycle:lifecycle-runtime-ktx:2.8.7")
    implementation("androidx.lifecycle:lifecycle-viewmodel-compose:2.8.7")
    implementation("androidx.compose.ui:ui")
    implementation("androidx.compose.ui:ui-tooling-preview")
    implementation("androidx.compose.material3:material3")
    debugImplementation("androidx.compose.ui:ui-tooling")
    testImplementation("junit:junit:4.13.2")
}
