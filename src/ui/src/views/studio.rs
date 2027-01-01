use cpui::{Align, IconName, Rect, Scrollbar, Shortcut, Style, Ui};

use super::controls::{EditFrame, Editors, FieldGroup, Number, control_id, integer};
use super::output::OutputEdit;
use super::workbench::*;
use crate::ffi::{Canvas, Commands, Input, Row, Studio};

const HIERARCHY: usize = 0;
const VIEWPORT: usize = 1;
const INSPECTOR: usize = 2;
const OPEN_HINT: &str = "Open a .peanut project or a .glb / .gltf scene";
const TREE_ROW_HEIGHT: f32 = 27.0;

pub(super) struct StudioView {
    tab: usize,
    dock: usize,
    inspector_tab: usize,
    tree_document: u64,
    revealed: u64,
    editors: Editors,
    output: OutputEdit,
}

impl Default for StudioView {
    fn default() -> Self {
        Self {
            tab: VIEWPORT,
            dock: 1,
            inspector_tab: 0,
            tree_document: 0,
            revealed: 0,
            editors: Editors::default(),
            output: OutputEdit::default(),
        }
    }
}

impl StudioView {
    pub fn draw(
        &mut self,
        ui: &mut Ui<'_>,
        input: &Input,
        model: &mut Studio,
        rows: &[Row],
        commands: &mut Commands,
    ) -> Canvas {
        self.editors.begin(input);
        let width = ui.window_size().0;
        let compact = width < 620.0;
        let split = (620.0..900.0).contains(&width);
        let frame = Frame::new(ui, compact || split, !model.error.is_empty());
        let mut edits = EditFrame::default();
        let mut menu_open = false;
        let canvas = ui.stack().w(frame.size.w).h(frame.size.h).children(|ui| {
            menu_open = toolbar(ui, frame.head, model, commands);
            let dock_width = (width * 0.37).floor().clamp(254.0, 300.0);
            let dock_x = width - dock_width;
            if split {
                tabs(
                    ui,
                    Rect::new(dock_x, frame.tabs.y, dock_width, frame.tabs.h),
                    &mut self.dock,
                    &["Scene", "Inspector"],
                );
            } else if compact {
                tabs(
                    ui,
                    frame.tabs,
                    &mut self.tab,
                    &["Scene", "Viewport", "Inspector"],
                );
            }

            let body = frame.body;
            let mut canvas = Canvas::default();
            if body.h > 0.0 {
                if compact {
                    match self.tab {
                        HIERARCHY => self.hierarchy(ui, body, model, rows, commands, false),
                        INSPECTOR => self.inspector(ui, body, input, model, commands, &mut edits),
                        _ => canvas = viewport(ui, body, input, model, commands),
                    }
                } else if split {
                    let dock = Rect::new(dock_x, body.y, dock_width, body.h);
                    if self.dock == 0 {
                        self.hierarchy(ui, dock, model, rows, commands, false);
                    } else {
                        self.inspector(ui, dock, input, model, commands, &mut edits);
                    }
                    canvas = viewport(
                        ui,
                        Rect::new(0.0, frame.tabs.y, dock_x, body.h + frame.tabs.h),
                        input,
                        model,
                        commands,
                    );
                } else {
                    let left = (body.w * 0.18).floor().clamp(180.0, 260.0);
                    let right = (body.w * 0.23).floor().clamp(265.0, 330.0);
                    self.hierarchy(
                        ui,
                        Rect::new(0.0, body.y, left, body.h),
                        model,
                        rows,
                        commands,
                        true,
                    );
                    self.inspector(
                        ui,
                        Rect::new(body.w - right, body.y, right, body.h),
                        input,
                        model,
                        commands,
                        &mut edits,
                    );
                    canvas = viewport(
                        ui,
                        Rect::new(left, body.y, body.w - left - right, body.h),
                        input,
                        model,
                        commands,
                    );
                }
            }

            if !model.error.is_empty() && frame.error.h > 0.0 {
                console(ui, frame.error, &model.error, commands);
            }
            studio_status(ui, frame.foot, model);
            canvas
        });
        project_shortcuts(ui, input, model, commands, edits.active() || menu_open);
        edits.apply(commands);
        if !input.focused {
            commands.active = 0;
        }
        canvas
    }

    fn hierarchy(
        &mut self,
        ui: &mut Ui<'_>,
        rect: Rect,
        model: &Studio,
        rows: &[Row],
        commands: &mut Commands,
        left: bool,
    ) {
        if self.tree_document != model.document || model.selected == 0 {
            self.tree_document = model.document;
            self.revealed = 0;
        }
        panel_body(ui, rect, "Scene", "Hierarchy", left, |ui, _, height| {
            if height <= 0.0 {
                return;
            }
            let title = if model.scene.is_empty() {
                if model.loaded {
                    "Untitled scene"
                } else {
                    "No scene open"
                }
            } else {
                &model.scene
            };
            ui.column()
                .w_fill()
                .h(height)
                .px(8)
                .py(7)
                .gap(6)
                .children(|ui| {
                    ui.text(title)
                        .w_fill()
                        .font_semibold()
                        .truncate_middle()
                        .tooltip(title);
                    if rows.is_empty() {
                        caption(
                            ui,
                            if model.loading {
                                "Opening scene…"
                            } else if model.loaded {
                                "This scene has no objects."
                            } else {
                                "Objects will appear here when you open a scene."
                            },
                        );
                        return;
                    }
                    ui.key(("hierarchy", model.document), |ui| {
                        let hierarchy_theme = cpui::Theme {
                            muted: cpui::Color::hex(0x30564e),
                            ..theme()
                        };
                        let list = ui.with_theme(hierarchy_theme, |ui| {
                            ui.list(rows.len())
                                .row_height(TREE_ROW_HEIGHT)
                                .h_fill()
                                .scrollbar_gutter()
                                .row_key(|i| (rows[i].object, rows[i].id))
                                .show(|ui, i| tree_row(ui, rect.w, &rows[i], i, model, commands))
                        });
                        if model.selected != 0
                            && self.revealed != model.selected
                            && let Some(i) = rows
                                .iter()
                                .position(|row| row.object && row.id == model.selected)
                        {
                            let top = i as f32 * ui.theme().text_size(TREE_ROW_HEIGHT);
                            let bottom = top + ui.theme().text_size(TREE_ROW_HEIGHT);
                            if ui.scroll_metrics(&list).is_some_and(|m| {
                                top >= m.offset - 0.5 && bottom <= m.offset + m.viewport + 0.5
                            }) {
                                self.revealed = model.selected;
                            } else {
                                ui.scroll_to_row(&list, i);
                            }
                        }
                    });
                });
        });
    }

    fn inspector(
        &mut self,
        ui: &mut Ui<'_>,
        rect: Rect,
        input: &Input,
        model: &mut Studio,
        commands: &mut Commands,
        edits: &mut EditFrame,
    ) {
        panel_body(ui, rect, "Inspector", "", false, |ui, width, height| {
            if height <= 0.0 {
                return;
            }
            ui.column()
                .w_fill()
                .h(height)
                .px(10)
                .py(8)
                .gap(8)
                .children(|ui| {
                    ui.segmented(&mut self.inspector_tab)
                        .aria_label("Inspector scope")
                        .w_fill()
                        .small()
                        .children(|group| {
                            group.item(0, "Object").icon(IconName::Cube);
                            group.item(1, "Scene").icon(IconName::Settings);
                        });
                    ui.key(("inspector", model.document, self.inspector_tab), |ui| {
                        ui.scroll()
                            .w_fill()
                            .h_fill()
                            .scrollbar_gutter()
                            .gap(6)
                            .disabled(model.loading)
                            .children(|ui| {
                                if self.inspector_tab == 0 {
                                    object_properties(
                                        &mut self.editors,
                                        ui,
                                        input,
                                        model,
                                        commands,
                                        edits,
                                        width,
                                    );
                                } else {
                                    self.output.draw(ui, model, edits, width);
                                    scene_properties(
                                        &mut self.editors,
                                        ui,
                                        input,
                                        model,
                                        commands,
                                        edits,
                                    );
                                }
                            });
                    });
                });
        });
    }
}

fn tree_row(
    ui: &mut Ui<'_>,
    width: f32,
    row: &Row,
    i: usize,
    model: &Studio,
    commands: &mut Commands,
) {
    let indent = (row.depth as f32 * 12.0).min((width - 110.0).max(0.0));
    let label = if !row.label.is_empty() {
        &row.label
    } else if row.object {
        "Unnamed object"
    } else {
        "Unnamed node"
    };
    let caret = if row.expanded {
        IconName::ChevronDown
    } else {
        IconName::ChevronRight
    };
    ui.row()
        .w_fill()
        .h(TREE_ROW_HEIGHT)
        .items_center()
        .pl(indent)
        .children(|ui| {
            if row.object && row.branch {
                let action = if row.expanded {
                    "Collapse children"
                } else {
                    "Expand children"
                };
                if ui
                    .button(action)
                    .icon(caret)
                    .icon_only()
                    .ghost()
                    .small()
                    .w(23)
                    .tooltip(action)
                    .clicked()
                {
                    commands.toggle = i as u64 + 1;
                }
            }
            if row.object {
                let mut selection = if commands.select != 0 {
                    commands.select
                } else {
                    model.selected
                };
                if ui
                    .sidebar_item(&mut selection, row.id, label)
                    .icon(IconName::Cube)
                    .tooltip(label)
                    .disabled(model.loading || row.id == 0)
                    .changed()
                {
                    commands.select = selection;
                }
            } else if row.branch {
                if ui
                    .sidebar_item(&mut false, true, label)
                    .icon(caret)
                    .tooltip(label)
                    .aria_label(format!(
                        "{} {label}",
                        if row.expanded { "Collapse" } else { "Expand" }
                    ))
                    .changed()
                {
                    commands.toggle = i as u64 + 1;
                }
            } else {
                ui.row()
                    .w_fill()
                    .items_center()
                    .px(8)
                    .gap(7)
                    .children(|ui| {
                        ui.icon(IconName::Circle).size(10).text_color(MUTED);
                        ui.text(label).w_fill().truncate().muted().tooltip(label);
                    });
            }
        });
}

fn toolbar(ui: &mut Ui<'_>, rect: Rect, model: &Studio, out: &mut Commands) -> bool {
    ui.container(at(
        Style::row()
            .px(10)
            .items_center()
            .gap(6)
            .bg(SHELL)
            .border_b(1, RULE),
        rect,
    ))
    .children(|ui| {
        let open = !model.loading;
        let render = model.loaded && !model.loading;
        let full = rect.w >= 830.0;
        let normal = rect.w >= 555.0;
        let save = model.can_save && !model.loading;
        let save_as = model.can_save_as && !model.loading;
        let undo = model.can_undo && !model.loading;
        let redo = model.can_redo && !model.loading;
        let mut menu_open = false;
        brand(ui, "Peanut Studio", rect.w >= 430.0);
        out.open |= ui
            .button("Open scene")
            .icon(IconName::FolderOpen)
            .small()
            .when(rect.w < 330.0, |b| b.icon_only())
            .disabled(!open)
            .tooltip(OPEN_HINT)
            .clicked();
        if normal {
            out.open_hdr |= ui
                .button("HDR")
                .icon(IconName::Image)
                .small()
                .disabled(!open)
                .tooltip("Open an HDR environment")
                .clicked();
            out.save |= ui
                .button("Save")
                .icon(IconName::Save)
                .small()
                .disabled(!save)
                .tooltip("Save project (Ctrl+S)")
                .clicked();
            if full {
                out.save_as |= ui
                    .button("Save As")
                    .small()
                    .disabled(!save_as)
                    .tooltip("Save a new project file (Ctrl+Shift+S)")
                    .clicked();
            }
            out.undo |= ui
                .button("Undo")
                .icon(IconName::Undo)
                .icon_only()
                .small()
                .ghost()
                .disabled(!undo)
                .tooltip("Undo (Ctrl+Z)")
                .clicked();
            out.redo |= ui
                .button("Redo")
                .icon(IconName::Redo)
                .icon_only()
                .small()
                .ghost()
                .disabled(!redo)
                .tooltip("Redo (Ctrl+Y or Ctrl+Shift+Z)")
                .clicked();
        }
        if !full {
            let menu = ui
                .button("File and edit commands")
                .icon(IconName::More)
                .icon_only()
                .ghost()
                .small()
                .tooltip("File and edit commands")
                .response();
            menu_open = ui
                .dropdown_menu(&menu)
                .children(|ui| {
                    if !normal {
                        out.open |= ui.menu_item("Open scene…").disabled(!open).clicked();
                        out.open_hdr |= ui.menu_item("Open HDR…").disabled(!open).clicked();
                        ui.menu_separator();
                        out.save |= ui
                            .menu_item("Save")
                            .shortcut(Shortcut::new('s').ctrl())
                            .disabled(!save)
                            .clicked();
                    }
                    out.save_as |= ui
                        .menu_item("Save As…")
                        .shortcut(Shortcut::new('s').ctrl().shift())
                        .disabled(!save_as)
                        .clicked();
                    if !normal {
                        ui.menu_separator();
                        out.undo |= ui
                            .menu_item("Undo")
                            .shortcut(Shortcut::new('z').ctrl())
                            .disabled(!undo)
                            .clicked();
                        out.redo |= ui
                            .menu_item("Redo")
                            .shortcut(Shortcut::new('y').ctrl())
                            .disabled(!redo)
                            .clicked();
                    }
                })
                .is_some();
        }
        ui.row()
            .w_fill()
            .items_center()
            .justify_end()
            .gap(7)
            .children(|ui| {
                if rect.w >= 640.0 {
                    let mut project = if model.project.is_empty() {
                        if model.loaded {
                            "Untitled".into()
                        } else {
                            "No project".into()
                        }
                    } else {
                        model.project.clone()
                    };
                    if model.dirty {
                        project.push_str("  •  Unsaved");
                    }
                    ui.text(&project)
                        .w_fill()
                        .text_align(Align::End)
                        .text_sm()
                        .text_color(if model.dirty { BUSY } else { MUTED })
                        .truncate_middle()
                        .tooltip(&project);
                }
                out.render |= ui
                    .button("Render")
                    .icon(IconName::Play)
                    .primary()
                    .small()
                    .when(rect.w < 280.0, |b| b.icon_only())
                    .disabled(!render)
                    .tooltip("Render the current view")
                    .clicked();
            });
        menu_open
    })
}

fn project_shortcuts(
    ui: &Ui<'_>,
    input: &Input,
    model: &Studio,
    out: &mut Commands,
    editing: bool,
) {
    if !input.focused
        || input.left
        || model.loading
        || editing
        || out.open
        || out.open_hdr
        || out.save
        || out.save_as
        || out.undo
        || out.redo
    {
        return;
    }
    // CPUI refuses key chords owned by text editing and popups. The GLFW
    // event additionally excludes autorepeat for project-level commands.
    let pressed = |key: i32, shift: bool| {
        input.keys.iter().any(|event| {
            event.key == key && event.action == 1 && event.mods & 0x0f == if shift { 3 } else { 2 }
        })
    };
    let shortcut = |chr: char, shift: bool| {
        if !pressed(chr.to_ascii_uppercase() as i32, shift) {
            return false;
        }
        let base = Shortcut::new(chr).ctrl();
        ui.shortcut_pressed(if shift { base.shift() } else { base })
    };
    out.save |= model.can_save && shortcut('s', false);
    out.save_as |= model.can_save_as && shortcut('s', true);
    out.undo |= model.can_undo && shortcut('z', false);
    out.redo |= model.can_redo && (shortcut('y', false) || shortcut('z', true));
}

fn console(ui: &mut Ui<'_>, rect: Rect, error: &str, out: &mut Commands) {
    ui.container(at(
        Style::column()
            .p(8)
            .gap(4)
            .bg(ERROR_BG)
            .border_t(1, cpui::Color::hex(0x805057))
            .overflow_hidden(),
        rect,
    ))
    .children(|ui| {
        ui.row().w_fill().items_center().gap(7).children(|ui| {
            ui.icon(IconName::Alert).size(15).text_color(ERROR);
            ui.text("Console · Action failed")
                .w_fill()
                .font_semibold()
                .text_color(ERROR)
                .truncate();
            out.dismiss |= ui.button("Dismiss").small().ghost().clicked();
        });
        ui.scroll()
            .w_fill()
            .h_fill()
            .scrollbar(Scrollbar::Auto)
            .children(|ui| {
                ui.text(error).text_sm().w_fill().selectable();
            });
    });
}

fn studio_status(ui: &mut Ui<'_>, rect: Rect, model: &Studio) {
    let image = model.image_width > 0 && model.image_height > 0;
    let tone = if !model.error.is_empty() {
        ERROR
    } else if model.loading || model.busy {
        BUSY
    } else if image {
        ACCENT
    } else {
        MUTED
    };
    let label = if !model.error.is_empty() {
        "Action failed"
    } else if !model.status.is_empty() {
        &model.status
    } else if model.loading {
        "Opening scene…"
    } else if model.busy {
        "Rendering preview…"
    } else if image {
        "Preview ready"
    } else if model.loaded {
        "Scene open"
    } else {
        "No scene open"
    };
    let details = if image {
        format!("Preview {} × {} px", model.image_width, model.image_height)
    } else {
        String::new()
    };
    status(ui, rect, tone, label, &details);
}

fn viewport(
    ui: &mut Ui<'_>,
    rect: Rect,
    input: &Input,
    model: &Studio,
    out: &mut Commands,
) -> Canvas {
    let name = model
        .cameras
        .iter()
        .position(|camera| camera.id == model.camera)
        .map_or_else(|| "Auto frame".to_owned(), |i| format!("Camera {}", i + 1));
    let detail = if model.loaded { &name } else { "Preview" };
    let hint = if !model.loaded || model.loading {
        ""
    } else if model.camera != 0 {
        "Click to select  /  Use Auto frame to orbit"
    } else {
        "Click to select  /  Right-drag to orbit  /  Scroll to zoom"
    };
    let rect = stage(ui, rect, "RTX Viewport", detail, hint);
    let surface = scene_surface(ui, rect);
    if model.image_width == 0 || model.image_height == 0 {
        empty_stage(ui, rect, model, out);
    }
    canvas(rect, input, surface, model.loaded && !model.loading)
}

fn empty_stage(ui: &mut Ui<'_>, rect: Rect, model: &Studio, out: &mut Commands) {
    if rect.h < 38.0 || rect.w < 100.0 {
        return;
    }
    let waiting = model.loading || model.busy;
    let open = !model.loaded && !waiting;
    let title = if model.loading {
        "Opening file…"
    } else if model.busy {
        "Preparing preview…"
    } else if model.loaded {
        "No preview yet"
    } else if rect.w >= 260.0 {
        "Open a project or scene"
    } else {
        "Open a scene"
    };
    let detail = if waiting {
        "The preview will appear here."
    } else if !model.error.is_empty() {
        "See the console for details."
    } else if model.loaded {
        "Render this view to see it here."
    } else {
        "Drop a .peanut, .glb or .gltf file here."
    };
    let height = rect.h.min(if open { 122.0 } else { 92.0 });
    let contents = Rect::new(rect.x, rect.y + (rect.h - height) * 0.5, rect.w, height);
    ui.container(at(Style::column().gap(7).center().px(10), contents))
        .children(|ui| {
            if rect.h >= 130.0 {
                ui.icon(IconName::Cube)
                    .size(25)
                    .text_color(if waiting { BUSY } else { ACCENT });
            }
            ui.text(title)
                .w_fill()
                .text_align(Align::Center)
                .text_size(20)
                .font_semibold()
                .truncate();
            if rect.h >= 90.0 {
                ui.text(detail)
                    .w_fill()
                    .text_align(Align::Center)
                    .text_sm()
                    .muted()
                    .truncate();
            }
            if open && rect.h >= 74.0 {
                out.open |= ui
                    .button("Open scene")
                    .icon(IconName::FolderOpen)
                    .primary()
                    .small()
                    .tooltip(OPEN_HINT)
                    .clicked();
            }
        });
}

fn object_properties(
    editors: &mut Editors,
    ui: &mut Ui<'_>,
    input: &Input,
    model: &mut Studio,
    out: &mut Commands,
    edits: &mut EditFrame,
    width: f32,
) {
    if model.selected == 0 || !model.loaded {
        ui.column().w_fill().p(8).gap(6).children(|ui| {
            ui.icon(IconName::Cube).size(18).text_color(MUTED);
            ui.text("No object selected").font_semibold();
            caption(
                ui,
                if model.loaded {
                    "Select an object in the hierarchy or viewport."
                } else {
                    "Open a scene to edit objects."
                },
            );
        });
        return;
    }
    let scope = [model.document, model.selected, 0];
    let data = &mut model.editor;
    section(ui, "Instance");
    Editors::name(ui, edits, control_id(scope, 1), &mut data.name);
    out.duplicate |= ui
        .button("Duplicate instance")
        .icon(IconName::Copy)
        .small()
        .w_fill()
        .clicked();

    section(ui, "Transform");
    let mut fields = editors.fields(input, edits);
    fields.triple(
        ui,
        FieldGroup::new(scope, 10, "World position"),
        &mut data.position,
        Number::position(0.01, 3),
        width,
    );
    fields.triple(
        ui,
        FieldGroup::new(scope, 20, "World rotation (°)"),
        &mut data.rotation,
        Number::position(0.25, 1),
        width,
    );
    fields.scalar(
        ui,
        control_id(scope, 30),
        "Uniform scale",
        &mut data.scale,
        Number::new(0.001, f32::MAX, 0.01, 3),
    );

    section(ui, "Material");
    if data.slots == 0 {
        caption(ui, "This object has no material slots.");
        return;
    }
    caption(ui, "Material slot");
    let materials: Vec<_> = (0..data.slots)
        .map(|i| (i, format!("Slot {}", i + 1)))
        .collect();
    let selection = ui
        .select(&mut data.slot, &materials)
        .w_fill()
        .small()
        .aria_label("Material slot")
        .response();
    edits.choice(control_id(scope, 31), selection);
    if selection.changed() {
        return;
    }

    let slot = [model.document, model.selected, u64::from(data.slot) + 1];
    let mut fields = editors.fields(input, edits);
    fields.color(
        ui,
        FieldGroup::new(slot, 40, "Base color"),
        &mut data.base,
        width,
    );
    fields.scalar(
        ui,
        control_id(slot, 50),
        "Metallic",
        &mut data.metallic,
        Number::new(0.0, 1.0, 0.005, 3),
    );
    fields.scalar(
        ui,
        control_id(slot, 51),
        "Roughness",
        &mut data.roughness,
        Number::new(0.0, 1.0, 0.005, 3),
    );
    fields.color(
        ui,
        FieldGroup::new(slot, 60, "Emission (HDR)"),
        &mut data.emission,
        width,
    );
}

fn scene_properties(
    editors: &mut Editors,
    ui: &mut Ui<'_>,
    input: &Input,
    model: &mut Studio,
    out: &mut Commands,
    edits: &mut EditFrame,
) {
    let scope = [model.document, 0, 0];
    section(ui, "Camera");
    let mut cameras = vec![(0, String::from("Auto frame"))];
    cameras.extend(model.cameras.iter().enumerate().map(|(i, camera)| {
        (
            camera.id,
            format!(
                "Camera {} · {}",
                i + 1,
                if camera.orthographic {
                    "Orthographic"
                } else {
                    "Perspective"
                }
            ),
        )
    }));
    edits.choice(
        control_id(scope, 6),
        ui.select(&mut model.camera, &cameras)
            .w_fill()
            .small()
            .aria_label("Camera view")
            .response(),
    );
    if model.camera == 0 {
        out.reset |= ui
            .button("Reset view")
            .icon(IconName::RotateCcw)
            .small()
            .w_fill()
            .disabled(!model.can_reset)
            .clicked();
    }

    section(ui, "Environment");
    let environment = if model.environment.is_empty() || model.environment == "Neutral" {
        "Neutral environment"
    } else {
        &model.environment
    };
    ui.text(environment)
        .w_fill()
        .truncate_middle()
        .tooltip(environment);
    let mut fields = editors.fields(input, edits);
    fields.scalar(
        ui,
        control_id(scope, 1),
        "Intensity",
        &mut model.intensity,
        Number::new(0.0, 16.0, 0.025, 3),
    );
    fields.scalar(
        ui,
        control_id(scope, 2),
        "Rotation (°)",
        &mut model.rotation,
        Number::new(-180.0, 180.0, 0.25, 1),
    );

    section(ui, "Render");
    fields.scalar(
        ui,
        control_id(scope, 3),
        "Exposure (EV)",
        &mut model.exposure,
        Number::new(-8.0, 8.0, 0.025, 3),
    );
    integer(
        ui,
        edits,
        control_id(scope, 4),
        "Samples per pixel",
        &mut model.samples,
        1..=64,
        true,
    );
    integer(
        ui,
        edits,
        control_id(scope, 5),
        "Max bounces",
        &mut model.bounces,
        1..=12,
        true,
    );

    section(ui, "Display");
    edits.choice(
        control_id(scope, 7),
        ui.checkbox(&mut model.denoise, "Denoise").response(),
    );
    caption(
        ui,
        "Cleans up the full-resolution image when the view is still.",
    );
    edits.choice(
        control_id(scope, 8),
        ui.checkbox(&mut model.interop, "CUDA / Vulkan interop")
            .response(),
    );
    caption(
        ui,
        "Shares the preview directly between CUDA and Vulkan when supported.",
    );
}
