import java.security.MessageDigest

plugins { id("com.android.application") }

val rimesVersion = rootProject.file("VERSION").readText().trim()
require(Regex("(0|[1-9][0-9]*)\\.(0|[1-9][0-9]*)\\.(0|[1-9][0-9]*)").matches(rimesVersion)) {
    "VERSION must contain MAJOR.MINOR.PATCH"
}
// Disposable debug upgrade fixture only. Release task graphs must never consume this override.
val updateFixtureCode = providers.gradleProperty("rimesUpdateFixtureVersionCode").orNull?.toInt()
if (updateFixtureCode != null) {
    require(updateFixtureCode > 0) { "Update fixture code must be positive" }
    gradle.taskGraph.whenReady {
        require(allTasks.none { it.name.contains("release", ignoreCase = true) }) {
            "rimesUpdateFixtureVersionCode is forbidden for release tasks"
        }
    }
}
// A practice service on the developer's own machine, for debug builds alone: see the README.
val practiceService = providers.gradleProperty("xsimePracticeService").orNull
if (practiceService != null) {
    require(Regex("http://127\\.0\\.0\\.1:[0-9]{2,5}").matches(practiceService)) { "A practice service answers on 127.0.0.1 only" }
}
val signingNames = listOf("RIMES_ANDROID_KEYSTORE", "RIMES_ANDROID_STORE_PASSWORD",
    "RIMES_ANDROID_KEY_ALIAS", "RIMES_ANDROID_KEY_PASSWORD")
val releaseCredentials = signingNames.associateWith { providers.environmentVariable(it).orNull }
val hasReleaseSigning = releaseCredentials.values.all { !it.isNullOrBlank() }
require(releaseCredentials.values.all { it.isNullOrBlank() } || hasReleaseSigning) {
    "Supply all four RIMES_ANDROID signing environment variables, or none for an unsigned build"
}
android {
    buildFeatures { buildConfig = true }
    testBuildType = providers.gradleProperty("rimesTestBuildType").getOrElse("debug")
    namespace = "org.scholay.rimes.android"
    compileSdk { version = release(37) { minorApiLevel = 2 } }
    defaultConfig {
        applicationId = "org.scholay.rimes.android"
        minSdk = 26
        targetSdk = 37
        testInstrumentationRunner = "org.scholay.rimes.android.EngineInstrumentation"
        ndk { abiFilters += listOf("arm64-v8a", "x86_64") }
        versionCode = 25
        if (updateFixtureCode != null) {
            require(updateFixtureCode < versionCode!!) { "Update fixture must be older than the normal package" }
            versionCode = updateFixtureCode
        }
        versionName = rimesVersion
    }
    ndkVersion = "29.0.14206865"
    sourceSets.getByName("androidTest").assets.srcDir(rootProject.file("../../Shared/AppUpdate/fixtures"))
    sourceSets.getByName("main") {
        assets.srcDir("build/generated/rime/assets")
        // One copy of the pet pictures for both phones; licence note in assets/licenses.
        assets.srcDir(rootProject.file("../ios/Resources/Pets"))
        jniLibs.srcDir("build/generated/rime/jniLibs")
        // The Java side of libxsime_service.so.
        java.srcDir(rootProject.file("../../Shared/ServiceCore/adapters/android/java"))
    }
    signingConfigs {
        if (hasReleaseSigning) {
            create("rimesRelease") {
                storeFile = file(releaseCredentials.getValue("RIMES_ANDROID_KEYSTORE")!!)
                require(storeFile!!.isFile) { "Release keystore does not exist" }
                storePassword = releaseCredentials.getValue("RIMES_ANDROID_STORE_PASSWORD")
                keyAlias = releaseCredentials.getValue("RIMES_ANDROID_KEY_ALIAS")
                keyPassword = releaseCredentials.getValue("RIMES_ANDROID_KEY_PASSWORD")
            }
        }
    }
    buildTypes {
        getByName("debug") {
            applicationIdSuffix = ".debug"
            buildConfigField("String", "SERVICE_ADDRESS", if (practiceService == null) "null" else "\"$practiceService\"")
        }
        getByName("release") {
            // The official service.
            buildConfigField("String", "SERVICE_ADDRESS", "null")
            isMinifyEnabled = false
            // Not used until the code is minified; the library finds these classes by name.
            proguardFile(rootProject.file("../../Shared/ServiceCore/adapters/android/consumer-rules.pro"))
            isDebuggable = false
            if (hasReleaseSigning) signingConfig = signingConfigs.getByName("rimesRelease")
        }
    }
    compileOptions {
        sourceCompatibility = JavaVersion.VERSION_17
        targetCompatibility = JavaVersion.VERSION_17
    }
}
// Reads the code a computer shows when the user pairs it. Only what stands here goes into the app.
val codeReader = "com.google.zxing:core:3.5.4"
val codeReaderSha256 = "71de5d89341b5fcf5dd89da7f44e84d825d0e084cdf3ec77c9abe26b0f0ceb13"
dependencies {
    implementation(project(":core"))
    implementation(codeReader) { isTransitive = false }
}
val codeReaderFile = configurations.detachedConfiguration(dependencies.create(codeReader)).apply { isTransitive = false }
val verifyCodeReader = tasks.register("verifyCodeReader") {
    val file: FileCollection = codeReaderFile
    val expected = codeReaderSha256
    inputs.files(file)
    doLast {
        val actual = MessageDigest.getInstance("SHA-256").digest(file.singleFile.readBytes()).joinToString("") { "%02x".format(it) }
        if (actual != expected) throw GradleException("ZXing Core is not the pinned file: $actual")
    }
}

tasks.named("preBuild") { dependsOn(rootProject.tasks.named("prepareOfficialPlugins")) }

// Generate with scripts/build-engine.py before Gradle; missing resources must fail closed.
tasks.register("verifyEngineResources", Exec::class) {
    commandLine("python3", "../scripts/verify-engine.py")
}
tasks.register("verifyOfflineDictionary", Exec::class) {
    commandLine("python3", "../resources/dictionary/verify-dictionary.py", "--check")
}
tasks.named("preBuild") { dependsOn("verifyEngineResources", "verifyOfflineDictionary", verifyCodeReader) }
