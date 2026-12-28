fn main() {
    // The icon and the statement that the window is sharp on every screen, compiled by the toolkit's own windres.
    println!("cargo:rerun-if-changed=resources");
    if std::path::Path::new("resources/launcher.res").is_file() { println!("cargo:rustc-link-arg-bins=resources/launcher.res"); println!("cargo:rustc-link-arg-bins=/MANIFEST:NO"); }
}
