//! A frame owns its editable values. No workspace, GPU handle or window crosses this seam.
mod runtime;
mod views;

use runtime::Frontend;

#[cxx::bridge(namespace = "peanut_ui")]
pub mod ffi {
    #[derive(Default)]
    struct KeyEvent {
        key: i32,
        mods: i32,
        action: i32,
    }
    #[derive(Default)]
    struct Input {
        width: u32,
        height: u32,
        scale: f32,
        time: f64,
        focused: bool,
        x: f32,
        y: f32,
        dx: f32,
        dy: f32,
        wheel: f32,
        left: bool,
        pressed: bool,
        released: bool,
        right: bool,
        right_pressed: bool,
        right_released: bool,
        mods: i32,
        keys: Vec<KeyEvent>,
        text: String,
        paste: String,
    }
    #[derive(Default)]
    struct Canvas {
        x: f32,
        y: f32,
        width: f32,
        height: f32,
        hovered: bool,
        damaged: bool,
        clipboard: String,
    }
    #[derive(Default)]
    struct Row {
        id: u64,
        depth: u32,
        label: String,
        object: bool,
        branch: bool,
        expanded: bool,
    }
    #[derive(Default)]
    struct Camera {
        id: u64,
        orthographic: bool,
    }
    #[derive(Default)]
    struct Inspector {
        name: String,
        position: [f32; 3],
        rotation: [f32; 3],
        scale: f32,
        slots: u32,
        slot: u32,
        base: [f32; 3],
        emission: [f32; 3],
        metallic: f32,
        roughness: f32,
    }
    #[derive(Default)]
    struct Studio {
        document: u64,
        scene: String,
        environment: String,
        project: String,
        status: String,
        error: String,
        dirty: bool,
        loaded: bool,
        loading: bool,
        busy: bool,
        image_width: u32,
        image_height: u32,
        output_width: u32,
        output_height: u32,
        can_save: bool,
        can_save_as: bool,
        can_undo: bool,
        can_redo: bool,
        selected: u64,
        editor: Inspector,
        cameras: Vec<Camera>,
        camera: u64,
        can_reset: bool,
        intensity: f32,
        rotation: f32,
        exposure: f32,
        samples: i32,
        bounces: i32,
        denoise: bool,
        interop: bool,
    }
    #[derive(Default)]
    struct Commands {
        open: bool,
        open_hdr: bool,
        save: bool,
        save_as: bool,
        undo: bool,
        redo: bool,
        render: bool,
        reset: bool,
        dismiss: bool,
        duplicate: bool,
        select: u64,
        toggle: u64,
        gesture: u64,
        active: u64,
        motion: bool,
    }
    #[derive(Default)]
    struct Sphere {
        position: [f32; 3],
        radius: f32,
        material: i32,
    }
    #[derive(Default)]
    struct Material {
        albedo: [f32; 3],
        roughness: f32,
        metallic: f32,
        emission: [f32; 3],
        power: f32,
    }
    #[derive(Default)]
    struct Demo {
        spheres: Vec<Sphere>,
        materials: Vec<Material>,
        milliseconds: f32,
        accumulate: bool,
        bounces: i32,
        can_denoise: bool,
        can_interop: bool,
        denoise: bool,
        interop: bool,
        reset: bool,
        render: bool,
        exit: bool,
    }

    extern "Rust" {
        type Frontend;
        fn create() -> Result<Box<Frontend>>;
        fn studio(
            self: &mut Frontend,
            input: &Input,
            model: &mut Studio,
            rows: &mut Vec<Row>,
            commands: &mut Commands,
        ) -> Result<Canvas>;
        fn spheres(self: &mut Frontend, input: &Input, model: &mut Demo) -> Result<Canvas>;
        fn pixels(self: &Frontend) -> &[u32];
    }
}

fn create() -> Result<Box<Frontend>, String> {
    Frontend::new().map(Box::new)
}
