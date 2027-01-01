mod controls;
mod output;
mod spheres;
mod studio;
mod workbench;

use crate::ffi::{Canvas, Commands, Demo, Input, Row, Studio};

#[derive(Default)]
pub(crate) struct Views {
    studio: studio::StudioView,
    spheres: spheres::SphereView,
}

impl Views {
    pub(crate) fn studio(
        &mut self,
        ui: &mut cpui::Ui<'_>,
        input: &Input,
        model: &mut Studio,
        rows: &[Row],
        commands: &mut Commands,
    ) -> Canvas {
        ui.with_theme(workbench::theme(), |ui| {
            ui.key("studio", |ui| {
                self.studio.draw(ui, input, model, rows, commands)
            })
        })
    }

    pub(crate) fn spheres(
        &mut self,
        ui: &mut cpui::Ui<'_>,
        input: &Input,
        model: &mut Demo,
    ) -> Canvas {
        ui.with_theme(workbench::theme(), |ui| {
            ui.key("sphere lab", |ui| self.spheres.draw(ui, input, model))
        })
    }
}
#[cfg(test)]
mod tests {
    use super::*;
    use cpui::accesskit::Role;
    use cpui::{App, Context, Key, Offscreen, Shortcut};
    use std::time::{Duration, Instant};

    struct Fixture {
        views: Views,
        input: Input,
        studio: Studio,
        demo: Demo,
        rows: Vec<Row>,
        commands: Commands,
        canvas: Canvas,
        spheres: bool,
    }

    impl App for Fixture {
        fn ui(&mut self, ui: &mut cpui::Ui<'_>) {
            self.canvas = if self.spheres {
                self.views.spheres(ui, &self.input, &mut self.demo)
            } else {
                self.views.studio(
                    ui,
                    &self.input,
                    &mut self.studio,
                    &self.rows,
                    &mut self.commands,
                )
            };
        }
    }

    struct Rig {
        ctx: Context,
        target: Offscreen,
        view: Fixture,
        now: Instant,
    }

    impl Rig {
        fn new(w: u32, h: u32, scale: f32) -> Self {
            let mut rig = Self {
                ctx: Context::new(cpui::Theme::dark()),
                target: Offscreen::new_physical(w, h, scale)
                    .unwrap()
                    .transparent(true),
                view: Fixture {
                    views: Views::default(),
                    input: Input {
                        width: w,
                        height: h,
                        scale,
                        focused: true,
                        ..Input::default()
                    },
                    studio: Studio {
                        document: 5,
                        loaded: true,
                        selected: 1,
                        image_width: 960,
                        image_height: 540,
                        output_width: 800,
                        output_height: 600,
                        can_save: true,
                        can_save_as: true,
                        can_undo: true,
                        can_redo: true,
                        scene: "Workshop".into(),
                        editor: crate::ffi::Inspector {
                            scale: 1.0,
                            name: "Fixture object".into(),
                            ..Default::default()
                        },
                        ..Studio::default()
                    },
                    demo: Demo::default(),
                    rows: vec![
                        Row {
                            id: 1,
                            object: true,
                            branch: true,
                            expanded: true,
                            label: "Fixture object".into(),
                            ..Row::default()
                        },
                        Row {
                            id: 2,
                            object: true,
                            depth: 1,
                            label: "Child".into(),
                            ..Row::default()
                        },
                    ],
                    commands: Commands::default(),
                    canvas: Canvas::default(),
                    spheres: false,
                },
                now: Instant::now(),
            };
            rig.frame();
            rig
        }

        fn frame(&mut self) {
            self.now += Duration::from_millis(34);
            self.ctx.input.time = Some(self.now);
            self.view.commands = Commands::default();
            self.ctx.frame(&mut self.target, &mut self.view);
        }

        fn pointer(&mut self, point: (f32, f32), down: bool) {
            self.ctx.input.pointer = Some(point);
            self.ctx.input.pressed = down && !self.view.input.left;
            self.ctx.input.released = !down && self.view.input.left;
            self.ctx.input.down = down;
            self.view.input.pressed = self.ctx.input.pressed;
            self.view.input.released = self.ctx.input.released;
            self.view.input.left = down;
            self.view.input.x = point.0 * self.view.input.scale;
            self.view.input.y = point.1 * self.view.input.scale;
            self.frame();
        }

        fn widget(&self, role: Role, label: &str) -> Option<cpui::accesskit::Rect> {
            self.ctx
                .accessibility()
                .nodes
                .into_iter()
                .find_map(|(_, node)| {
                    (node.role() == role && node.label() == Some(label))
                        .then(|| node.bounds())
                        .flatten()
                })
        }

        fn center(&self, role: Role, label: &str) -> (f32, f32) {
            let bounds = self
                .widget(role, label)
                .unwrap_or_else(|| panic!("missing {role:?}: {label}"));
            assert!(
                bounds.x1 > bounds.x0 && bounds.y1 > bounds.y0,
                "{label}: {bounds:?}"
            );
            (
                ((bounds.x1 + bounds.x0) * 0.5) as f32,
                ((bounds.y1 + bounds.y0) * 0.5) as f32,
            )
        }

        fn click(&mut self, role: Role, label: &str) {
            let point = self.center(role, label);
            self.pointer(point, true);
            self.pointer(point, false);
        }

        fn shortcut(&mut self, letter: char, shift: bool) {
            let shortcut = Shortcut::new(letter).ctrl();
            self.ctx
                .input
                .push_shortcut(if shift { shortcut.shift() } else { shortcut });
            self.view.input.keys.push(crate::ffi::KeyEvent {
                key: letter.to_ascii_uppercase() as i32,
                mods: if shift { 3 } else { 2 },
                action: 1,
            });
            self.frame();
            self.view.input.keys.clear();
        }

        fn replace_text(&mut self, label: &str, text: &str) {
            self.click(Role::TextInput, label);
            self.ctx.input.push_key(Key::SelectAll);
            self.ctx.input.text.push_str(text);
            self.frame();
        }

        fn output_size(&self) -> (u32, u32) {
            let studio = &self.view.studio;
            (studio.output_width, studio.output_height)
        }

        fn show_scene_inspector(&mut self) {
            let group = self.widget(Role::RadioGroup, "Inspector scope").unwrap();
            let scene = self
                .ctx
                .accessibility()
                .nodes
                .into_iter()
                .find_map(|(_, node)| {
                    let bounds = node.bounds()?;
                    (node.role() == Role::RadioButton
                        && node.label() == Some("Scene")
                        && bounds.y0 >= group.y0
                        && bounds.y1 <= group.y1)
                        .then_some(bounds)
                })
                .expect("missing Scene segment inside Inspector scope");
            let point = (
                ((scene.x0 + scene.x1) * 0.5) as f32,
                ((scene.y0 + scene.y1) * 0.5) as f32,
            );
            self.pointer(point, true);
            self.pointer(point, false);
        }
    }

    #[test]
    fn hdr_dpi_split_view_leaves_real_pixel_hole_and_console_outside_the_hit_region() {
        let mut rig = Rig::new(1440, 860, 2.0);
        let (x, y) = (200.0, 160.0);
        rig.pointer((x, y), false);
        let canvas = &rig.view.canvas;
        assert!(canvas.hovered);
        assert!(canvas.width > 410.0 && canvas.width < 475.0);
        assert!(canvas.height < 380.0);
        let image = rig.target.snapshot();
        let pixel = |x: usize, y: usize| image.pixels[y * image.width as usize + x];
        assert_eq!(
            pixel(400, 320) >> 24,
            0,
            "scene must show through the overlay"
        );
        assert_eq!(pixel(1420, 300) >> 24, 255, "inspector must be opaque");
        assert_eq!(pixel(400, 853) >> 24, 255, "status bar must be opaque");

        rig.view.studio.error =
            "Asset could not be opened.\nThe previously presented frame is unchanged.".into();
        rig.pointer((x, 355.0), false);
        assert!(!rig.view.canvas.hovered);
        rig.click(Role::Button, "Dismiss");
        assert!(rig.view.commands.dismiss);
    }

    #[test]
    fn popup_blocks_viewport_and_scene_shortcuts() {
        let mut rig = Rig::new(510, 398, 1.0);
        rig.click(Role::Button, "File and edit commands");
        let menu = rig.center(Role::MenuItem, "Save As…");
        assert!(
            menu.1 > rig.view.canvas.y,
            "the menu should cover part of the stage"
        );
        rig.pointer(menu, false);
        assert!(!rig.view.canvas.hovered);
        rig.shortcut('s', false);
        assert!(!rig.view.commands.save);
        rig.ctx.input.push_key(Key::Escape);
        rig.frame();
        rig.pointer(menu, false);
        assert!(rig.view.canvas.hovered);
        rig.shortcut('s', false);
        assert!(rig.view.commands.save);
    }

    #[test]
    fn hierarchy_commands_match_flattened_rows_and_reveal_external_selection() {
        let mut rig = Rig::new(1150, 520, 1.0);
        rig.click(Role::Button, "Collapse children");
        assert_eq!(rig.view.commands.toggle, 1);
        assert_eq!(rig.view.commands.select, 0);
        rig.click(Role::Link, "Child");
        assert_eq!(rig.view.commands.select, 2);
        assert_eq!(rig.view.commands.toggle, 0);

        rig.view.rows.extend((3..=350).map(|i| Row {
            id: i,
            label: format!("Object {i}"),
            object: true,
            ..Row::default()
        }));
        rig.view.studio.selected = 350;
        rig.frame();
        let bounds = rig
            .widget(Role::Link, "Object 350")
            .expect("selected row was not built");
        assert!(bounds.y1 > bounds.y0 && bounds.y1 <= 520.0);
    }

    #[test]
    fn text_editing_and_dragging_keep_consistent_history_boundaries() {
        let mut rig = Rig::new(1440, 860, 2.0);
        rig.click(Role::TextInput, "Object name");
        rig.ctx.input.push_key(Key::SelectAll);
        rig.ctx.input.text.push_str("Crème");
        rig.frame();
        let name_id = rig.view.commands.gesture;
        assert_eq!(rig.view.studio.editor.name, "Crème");
        assert_ne!(name_id, 0);
        assert_eq!(rig.view.commands.active, name_id);
        assert!(!rig.view.commands.motion);

        rig.shortcut('z', false);
        assert!(!rig.view.commands.undo);
        rig.ctx.input.push_key(Key::Enter);
        rig.frame();
        assert_eq!(rig.view.commands.active, 0);

        let x = rig.center(Role::Button, "World position X");
        rig.pointer(x, true);
        rig.pointer((x.0 + 18.0, x.1), true);
        let drag_id = rig.view.commands.gesture;
        assert_ne!(drag_id, 0);
        assert_ne!(drag_id, name_id);
        assert_eq!(rig.view.commands.active, drag_id);
        assert!(rig.view.commands.motion);
        let updated = rig.view.studio.editor.position[0];
        assert!(
            (updated - 0.18).abs() < 0.001,
            "gesture must use logical delta, got {updated}"
        );
        rig.frame();
        assert_eq!(rig.view.studio.editor.position[0], updated);
        rig.pointer((x.0 + 21.0, x.1), false);
        assert_eq!(rig.view.commands.active, 0);
        assert_eq!(rig.view.commands.gesture, drag_id);
        assert!(!rig.view.commands.motion);
        assert!((rig.view.studio.editor.position[0] - 0.21).abs() < 0.001);

        // Press the same grip immediately, with no idle frame after release.
        let first_end = rig.view.studio.editor.position[0];
        rig.pointer(x, true);
        assert_eq!(
            rig.view.studio.editor.position[0], first_end,
            "pressing the grip again must keep the previous release value"
        );
        assert_eq!(rig.view.commands.gesture, 0);
        assert_eq!(rig.view.commands.active, drag_id);
        assert!(!rig.view.commands.motion);
        rig.frame();
        assert_eq!(rig.view.studio.editor.position[0], first_end);

        rig.pointer((x.0 + 7.0, x.1), true);
        assert!((rig.view.studio.editor.position[0] - 0.28).abs() < 0.001);
        assert_eq!(rig.view.commands.gesture, drag_id);
        assert_eq!(rig.view.commands.active, drag_id);
        assert!(rig.view.commands.motion);

        rig.pointer((x.0 + 10.0, x.1), false);
        assert!((rig.view.studio.editor.position[0] - 0.31).abs() < 0.001);
        assert_eq!(rig.view.commands.gesture, drag_id);
        assert_eq!(rig.view.commands.active, 0);
        assert!(!rig.view.commands.motion);
    }

    #[test]
    fn output_size_is_a_validated_pair_and_keeps_actual_preview_pixels_separate() {
        let mut rig = Rig::new(1440, 860, 2.0);
        rig.show_scene_inspector();
        let width = rig.widget(Role::TextInput, "Output width").unwrap();
        let height = rig.widget(Role::TextInput, "Output height").unwrap();
        assert!(width.x1 + 1.0 < height.x0 && height.x1 <= 720.0);
        assert!(width.x1 - width.x0 >= 60.0 && height.x1 - height.x0 >= 60.0);

        rig.replace_text("Output width", "8192");
        assert_eq!(rig.output_size(), (800, 600));
        assert_ne!(rig.view.commands.active, 0);
        assert_eq!(rig.view.commands.gesture, 0);
        rig.shortcut('s', false);
        assert!(!rig.view.commands.save);

        rig.replace_text("Output height", "2049");
        rig.ctx.input.push_key(Key::Enter);
        rig.frame();
        assert_eq!(rig.output_size(), (800, 600));
        assert_eq!(rig.view.commands.gesture, 0);
        assert!(rig.ctx.accessibility().nodes.iter().any(|(_, node)| {
            node.role() == Role::Label
                && node.value() == Some("Width × height must be at most 16,777,216 pixels.")
        }));

        rig.replace_text("Output height", "2048");
        rig.ctx.input.push_key(Key::Enter);
        rig.frame();
        assert_eq!(rig.output_size(), (8192, 2048));
        assert_ne!(rig.view.commands.gesture, 0);
        assert_eq!(rig.view.commands.active, 0);
        assert!(!rig.view.commands.motion && !rig.view.commands.render);

        rig.replace_text("Output width", "853");
        rig.replace_text("Output height", "479");
        rig.click(Role::Button, "Apply size");
        assert_eq!(rig.output_size(), (853, 479));
        assert_eq!(
            (rig.view.studio.image_width, rig.view.studio.image_height),
            (960, 540)
        );
        assert!(rig.ctx.accessibility().nodes.iter().any(|(_, node)| {
            node.role() == Role::Label && node.value() == Some("Preview 960 × 540 px")
        }));
    }

    #[test]
    fn output_presets_respect_loading_and_new_projects_discard_the_previous_draft() {
        let mut rig = Rig::new(1440, 860, 2.0);
        rig.show_scene_inspector();
        rig.replace_text("Output width", "777");
        rig.view.studio.loading = true;
        rig.frame();
        rig.click(Role::Button, "Apply size");
        assert_eq!(rig.output_size(), (800, 600));
        assert_eq!(rig.view.commands.gesture, 0);
        assert_eq!(rig.view.commands.active, 0);

        rig.view.studio.loading = false;
        rig.view.studio.document += 1;
        rig.view.studio.output_width = 1281;
        rig.view.studio.output_height = 721;
        rig.frame();
        assert!(rig.ctx.accessibility().nodes.iter().any(|(_, node)| {
            node.label() == Some("Output width") && node.value() == Some("1281")
        }));
        assert!(rig.ctx.accessibility().nodes.iter().any(|(_, node)| {
            node.label() == Some("Output height") && node.value() == Some("721")
        }));
        rig.click(Role::ComboBox, "Output preset");
        rig.click(Role::ListBoxOption, "1920 × 1080 (Full HD)");
        assert_eq!(rig.output_size(), (1920, 1080));
        assert_ne!(rig.view.commands.gesture, 0);
    }

    #[test]
    fn sphere_demo_does_not_offer_unsupported_render_options() {
        let mut rig = Rig::new(720, 460, 1.0);
        rig.view.spheres = true;
        rig.frame();
        assert!(rig.widget(Role::CheckBox, "Denoise").is_none());
        assert!(
            rig.widget(Role::CheckBox, "CUDA / Vulkan interop")
                .is_none()
        );
        rig.view.demo.can_denoise = true;
        rig.view.demo.can_interop = true;
        rig.frame();
        assert!(rig.widget(Role::CheckBox, "Denoise").is_some());
        assert!(
            rig.widget(Role::CheckBox, "CUDA / Vulkan interop")
                .is_some()
        );
        rig.click(Role::CheckBox, "Denoise");
        assert!(rig.view.demo.denoise);
        rig.click(Role::Button, "Reset");
        assert!(rig.view.demo.reset);
    }
}
