use cpui::{IconName, Rect, Style, Ui};

use super::controls::{EditFrame, Editors, FieldGroup, Number, control_id, integer};
use super::workbench::*;
use crate::ffi::{Canvas, Demo, Input};

const VIEW: usize = 0;
const RENDER: usize = 1;
const GEOMETRY: usize = 2;
const MATERIALS: usize = 3;

#[derive(Default)]
pub(super) struct SphereView {
    tab: usize,
    dock: usize,
    sphere: usize,
    material: usize,
    editors: Editors,
}

impl SphereView {
    pub fn draw(&mut self, ui: &mut Ui<'_>, input: &Input, demo: &mut Demo) -> Canvas {
        let separate = ui.window_size().0 >= 620.0;
        let frame = Frame::new(ui, true, false);
        self.editors.begin(input);
        self.sphere = self.sphere.min(demo.spheres.len().saturating_sub(1));
        self.material = self.material.min(demo.materials.len().saturating_sub(1));
        ui.stack().w(frame.size.w).h(frame.size.h).children(|ui| {
            toolbar(ui, frame.head, demo);
            let mut canvas = Canvas::default();
            if separate {
                let side = (frame.size.w * 0.32).floor().clamp(260.0, 350.0);
                let split = frame.size.w - side;
                tabs(
                    ui,
                    Rect::new(split, frame.tabs.y, side, frame.tabs.h),
                    &mut self.dock,
                    &["Render", "Spheres", "Materials"],
                );
                if frame.body.h > 0.0 {
                    let stage_box =
                        Rect::new(0.0, frame.tabs.y, split, frame.body.h + frame.tabs.h);
                    canvas = viewport(ui, stage_box, input);
                    let dock_box = Rect::new(split, frame.body.y, side, frame.body.h);
                    self.panel(ui, dock_box, input, demo, self.dock + RENDER);
                }
            } else {
                tabs(
                    ui,
                    frame.tabs,
                    &mut self.tab,
                    &["Viewport", "Render", "Spheres", "Materials"],
                );
                if frame.body.h > 0.0 {
                    if self.tab == VIEW {
                        canvas = viewport(ui, frame.body, input);
                    } else {
                        self.panel(ui, frame.body, input, demo, self.tab);
                    }
                }
            }
            let info = if demo.milliseconds.is_finite() {
                format!("{:.2} ms", demo.milliseconds)
            } else {
                "— ms".to_owned()
            };
            status(
                ui,
                frame.foot,
                ACCENT,
                if demo.accumulate {
                    "Accumulation on"
                } else {
                    "Single frame"
                },
                &info,
            );
            canvas
        })
    }

    fn panel(&mut self, ui: &mut Ui<'_>, rect: Rect, input: &Input, demo: &mut Demo, tab: usize) {
        let (title, badge) = match tab {
            GEOMETRY => ("Scene geometry", format!("{} spheres", demo.spheres.len())),
            MATERIALS => ("Materials", format!("{} slots", demo.materials.len())),
            _ => ("Render settings", String::new()),
        };
        panel_body(ui, rect, title, &badge, false, |ui, width, height| {
            if height > 0.0 {
                ui.key(("sphere panel", tab), |ui| {
                    ui.scroll()
                        .w_fill()
                        .h(height)
                        .px(11)
                        .py(8)
                        .gap(6)
                        .scrollbar_gutter()
                        .children(|ui| match tab {
                            GEOMETRY => self.geometry(ui, input, demo, width),
                            MATERIALS => self.materials(ui, input, demo, width),
                            _ => render_settings(ui, demo),
                        });
                });
            }
        });
    }

    fn geometry(&mut self, ui: &mut Ui<'_>, input: &Input, demo: &mut Demo, width: f32) {
        if demo.spheres.is_empty() {
            caption(ui, "There are no spheres in the scene.");
            return;
        }
        let spheres: Vec<_> = (0..demo.spheres.len())
            .map(|i| (i, format!("Sphere {}", i + 1)))
            .collect();
        caption(ui, "Sphere");
        ui.select(&mut self.sphere, &spheres)
            .w_fill()
            .small()
            .aria_label("Sphere to edit");
        let scope = [1, self.sphere as u64, 0];
        let sphere = &mut demo.spheres[self.sphere];
        let mut edits = EditFrame::default();
        let mut fields = self.editors.fields(input, &mut edits);
        section(ui, "Transform");
        fields.triple(
            ui,
            FieldGroup::new(scope, 10, "Position"),
            &mut sphere.position,
            Number::position(0.1, 2),
            width,
        );
        fields.scalar(
            ui,
            control_id(scope, 20),
            "Radius",
            &mut sphere.radius,
            Number::new(0.001, f32::MAX, 0.1, 3),
        );
        section(ui, "Surface");
        if demo.materials.is_empty() {
            caption(ui, "No materials available.");
        } else {
            let labels: Vec<_> = (0..demo.materials.len())
                .map(|i| (i as i32, format!("Material {}", i + 1)))
                .collect();
            caption(ui, "Assigned material");
            ui.select(&mut sphere.material, &labels)
                .w_fill()
                .small()
                .aria_label("Assigned material");
        }
    }

    fn materials(&mut self, ui: &mut Ui<'_>, input: &Input, demo: &mut Demo, width: f32) {
        if demo.materials.is_empty() {
            caption(ui, "There are no materials in the scene.");
            return;
        }
        let options: Vec<_> = (0..demo.materials.len())
            .map(|i| (i, format!("Material {}", i + 1)))
            .collect();
        caption(ui, "Material");
        ui.select(&mut self.material, &options)
            .w_fill()
            .small()
            .aria_label("Material to edit");
        let scope = [2, self.material as u64, 0];
        let material = &mut demo.materials[self.material];
        let mut edits = EditFrame::default();
        let mut fields = self.editors.fields(input, &mut edits);
        section(ui, "Surface");
        fields.color(
            ui,
            FieldGroup::new(scope, 10, "Albedo"),
            &mut material.albedo,
            width,
        );
        fields.scalar(
            ui,
            control_id(scope, 20),
            "Roughness",
            &mut material.roughness,
            Number::new(0.0, 1.0, 0.05, 3),
        );
        fields.scalar(
            ui,
            control_id(scope, 21),
            "Metallic",
            &mut material.metallic,
            Number::new(0.0, 1.0, 0.05, 3),
        );
        section(ui, "Light emission");
        fields.color(
            ui,
            FieldGroup::new(scope, 30, "Emission color"),
            &mut material.emission,
            width,
        );
        fields.scalar(
            ui,
            control_id(scope, 40),
            "Emission power",
            &mut material.power,
            Number::new(0.0, f32::MAX, 0.05, 3),
        );
    }
}

fn toolbar(ui: &mut Ui<'_>, rect: Rect, demo: &mut Demo) {
    ui.container(at(
        Style::row()
            .px(10)
            .gap(7)
            .items_center()
            .bg(SHELL)
            .border_b(1, RULE),
        rect,
    ))
    .children(|ui| {
        brand(ui, "Sphere Demo", rect.w >= 294.0);
        ui.row()
            .w_fill()
            .gap(6)
            .items_center()
            .justify_end()
            .children(|ui| {
                let icons = rect.w < 430.0;
                demo.exit |= ui
                    .button("Exit")
                    .icon(IconName::LogOut)
                    .small()
                    .ghost()
                    .when(icons, |b| b.icon_only())
                    .tooltip("Close the sphere demo")
                    .clicked();
                demo.reset |= ui
                    .button("Reset")
                    .icon(IconName::RotateCcw)
                    .small()
                    .when(icons, |b| b.icon_only())
                    .tooltip("Reset accumulation")
                    .clicked();
                demo.render |= ui
                    .button("Render")
                    .icon(IconName::Play)
                    .primary()
                    .small()
                    .when(rect.w < 230.0, |b| b.icon_only())
                    .tooltip("Render the current view")
                    .clicked();
            });
    });
}

fn render_settings(ui: &mut Ui<'_>, demo: &mut Demo) {
    let mut edits = EditFrame::default();
    ui.checkbox(&mut demo.accumulate, "Accumulate samples");
    integer(
        ui,
        &mut edits,
        control_id([3, 0, 0], 1),
        "Max bounces",
        &mut demo.bounces,
        1..=20,
        true,
    );
    if demo.can_denoise || demo.can_interop {
        section(ui, "Display");
        if demo.can_denoise {
            ui.checkbox(&mut demo.denoise, "Denoise");
        }
        if demo.can_interop {
            ui.checkbox(&mut demo.interop, "CUDA / Vulkan interop");
        }
    }
}

fn viewport(ui: &mut Ui<'_>, rect: Rect, input: &Input) -> Canvas {
    let rect = stage(
        ui,
        rect,
        "Viewport",
        "",
        "Hold right mouse  /  WASD to move  /  Q and E for height",
    );
    canvas(rect, input, scene_surface(ui, rect), true)
}
