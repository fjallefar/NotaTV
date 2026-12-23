import java.util.Properties

plugins {
    id("com.android.application")
}

// The app and the box have the same version (../VERSION): the phone page inside the app is the box's own.
val notaVersion = rootProject.file("../VERSION").readText().trim()
val notaCode = notaVersion.split(".").map { it.toInt() }.let { (a, b, c) -> a * 1_000_000 + b * 1_000 + c }

// Release signing: android/keystore.properties or the file named by NOTATV_KEYSTORE_PROPERTIES (storeFile,
// storePassword, keyAlias, keyPassword). Never in git. Without it a release build stops: an APK signed with
// another key cannot update the installed app.
val signing = Properties().apply {
    val f = System.getenv("NOTATV_KEYSTORE_PROPERTIES")?.let(::File) ?: rootProject.file("keystore.properties")
    if (f.isFile) f.inputStream().use { load(it) }
}

android {
    namespace = "tv.nota.remote"
    compileSdk {
        version = release(37) { minorApiLevel = 2 }
    }
    defaultConfig {
        applicationId = "tv.nota.remote"
        minSdk = 26
        targetSdk = 36
        versionCode = notaCode
        versionName = notaVersion
    }
    signingConfigs {
        if (!signing.isEmpty) create("release") {
            storeFile = file(signing.getProperty("storeFile"))
            storePassword = signing.getProperty("storePassword")
            keyAlias = signing.getProperty("keyAlias")
            keyPassword = signing.getProperty("keyPassword")
        }
    }
    buildTypes {
        release {
            isMinifyEnabled = true
            isShrinkResources = true
            proguardFiles(getDefaultProguardFile("proguard-android-optimize.txt"))
            signingConfig = signingConfigs.findByName("release")
        }
    }
    compileOptions {
        sourceCompatibility = JavaVersion.VERSION_17
        targetCompatibility = JavaVersion.VERSION_17
    }
}

/** The phone page, its crypto and the translations, straight from the box's sources - no copy in git. */
abstract class PageAssets : DefaultTask() {
    @get:InputFiles abstract val page: ConfigurableFileCollection
    @get:InputFiles abstract val lang: ConfigurableFileCollection
    @get:InputFiles abstract val art: ConfigurableFileCollection
    @get:OutputDirectory abstract val out: DirectoryProperty
    @get:javax.inject.Inject abstract val fs: FileSystemOperations

    @TaskAction fun run() {
        fs.sync {
            into(out)
            from(page) { into("www") }
            from(lang) { into("www/lang") }
            from(art) { into("www/art") }
        }
    }
}
val pageAssets = tasks.register<PageAssets>("pageAssets") {
    val repo = rootProject.projectDir.parentFile
    val www = repo.resolve("external/board/notatv/rootfs-overlay/usr/share/notatv/www")
    page.from(www.resolve("index.html"), www.resolve("nacl-fast.min.js"))
    lang.from(fileTree(repo.resolve("src/shell/assets/lang")) { include("*.po") })
    art.from(fileTree(repo.resolve("src/shell/assets/home")) { include("thumb-*.jpg") })
}
androidComponents {
    onVariants { it.sources.assets?.addGeneratedSourceDirectory(pageAssets, PageAssets::out) }
}

tasks.matching { it.name == "assembleRelease" }.configureEach {
    val signed = !signing.isEmpty
    doFirst { if (!signed) throw GradleException("No signing key: see android/README.md") }
}

dependencies {
    implementation("androidx.activity:activity:1.13.0")
    implementation("com.journeyapps:zxing-android-embedded:4.3.0")
    testImplementation("junit:junit:4.13.2")
}
