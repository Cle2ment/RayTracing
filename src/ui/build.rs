fn main() {
    cxx_build::bridge("src/lib.rs")
        .std("c++17")
        .compile("peanut-ui-bridge");
    println!("cargo:rerun-if-changed=src/lib.rs");
}
