use std::ops::RangeInclusive;

use cpui::{Color, CursorIcon, IconName, Response, Sizing, Style, Ui};

use super::workbench::{caption, dpi};
use crate::ffi::{Commands, Input};

/// Instance, slot and channel are all part of a control's identity. This is a
/// frame protocol identifier, independent of CPUI's layout or the label text.
pub(super) fn control_id(scope: [u64; 3], field: u64) -> u64 {
    [scope[0], scope[1], scope[2], field]
        .into_iter()
        .fold(0x6a09_e667_f3bc_c909_u64, |seed, part| {
            let bits = seed ^ part.wrapping_add(0x9e37_79b9_7f4a_7c15);
            let bits = (bits ^ (bits >> 30)).wrapping_mul(0xbf58_476d_1ce4_e5b9);
            let bits = (bits ^ (bits >> 27)).wrapping_mul(0x94d0_49bb_1331_11eb);
            bits ^ (bits >> 31)
        })
        .max(1)
}

#[derive(Clone, Copy)]
struct Drag {
    id: u64,
    start_x: f32,
    start_value: f32,
}

impl Drag {
    fn at(self, x: f32, spec: Number) -> Option<f32> {
        let distance = f64::from(x) - f64::from(self.start_x);
        if distance == 0.0 {
            return self.start_value.is_finite().then_some(self.start_value);
        }
        let value = f64::from(self.start_value) + distance * f64::from(spec.step);
        value
            .is_finite()
            .then(|| value.clamp(f64::from(spec.min), f64::from(spec.max)) as f32)
    }
}

#[derive(Clone, Copy)]
enum Grip {
    Held(Drag),
    Finishing(Drag),
}

#[derive(Default)]
pub(super) struct Editors {
    grip: Option<Grip>,
    picker_drag: u64,
}

#[derive(Default)]
pub(super) struct EditFrame {
    active: u64,
    gesture: u64,
    motion: bool,
}

impl EditFrame {
    pub fn active(&self) -> bool {
        self.active != 0
    }

    pub fn choice(&mut self, id: u64, response: Response) {
        self.record(id, false, response.changed(), false);
    }

    pub fn track_draft(&mut self, id: u64, focused: bool) {
        self.record(id, focused, false, false);
    }

    pub fn commit(&mut self, id: u64) {
        self.record(id, false, true, false);
    }

    fn record(&mut self, id: u64, active: bool, changed: bool, dragging: bool) {
        if active {
            self.active = id;
        }
        if changed {
            self.gesture = id;
            self.motion |= dragging;
        }
    }

    pub fn apply(self, commands: &mut Commands) {
        commands.active = self.active;
        if self.gesture != 0 {
            commands.gesture = self.gesture;
            commands.motion |= self.motion;
        }
    }
}

#[derive(Clone, Copy)]
pub(super) struct Number {
    min: f32,
    max: f32,
    step: f32,
    digits: usize,
}

impl Number {
    pub const fn new(min: f32, max: f32, step: f32, digits: usize) -> Self {
        Self {
            min,
            max,
            step,
            digits,
        }
    }

    pub const fn position(step: f32, digits: usize) -> Self {
        Self::new(-f32::MAX, f32::MAX, step, digits)
    }
}

/// Related controls share an identity scope and an accessible label stem.
#[derive(Clone, Copy)]
pub(super) struct FieldGroup<'a> {
    scope: [u64; 3],
    first: u64,
    label: &'a str,
}

impl<'a> FieldGroup<'a> {
    pub fn new(scope: [u64; 3], first: u64, label: &'a str) -> Self {
        Self {
            scope,
            first,
            label,
        }
    }

    fn id(self, offset: u64) -> u64 {
        control_id(self.scope, self.first + offset)
    }
}

struct Components<'a> {
    group: FieldGroup<'a>,
    axes: [&'static str; 3],
    number: Number,
}

const AXIS_FIELD_GAP: f32 = 3.0;
const COMPONENT_GAP: f32 = 5.0;

#[derive(Clone, Copy)]
struct AxisCell {
    label: &'static str,
    width: f32,
}

impl AxisCell {
    fn grip_width(self) -> f32 {
        23.0_f32.min((self.width - AXIS_FIELD_GAP).max(0.0) / 2.0)
    }

    fn input_width(self) -> f32 {
        (self.width - self.grip_width() - AXIS_FIELD_GAP).max(0.0)
    }
}

/// Binds the persistent drag state to one UI pass's input and edit report.
pub(super) struct Fields<'a> {
    editor: &'a mut Editors,
    input: &'a Input,
    edits: &'a mut EditFrame,
}

impl Editors {
    pub fn begin(&mut self, input: &Input) {
        self.grip = if !input.focused {
            None
        } else {
            match (input.left, input.released, self.grip) {
                (true, _, Some(Grip::Held(drag))) => Some(Grip::Held(drag)),
                // CPUI may not deliver the release response until a later pass.
                // Keep its anchor only for that release, never for a new hold.
                (false, true, Some(Grip::Held(drag) | Grip::Finishing(drag))) => {
                    Some(Grip::Finishing(drag))
                }
                _ => None,
            }
        };
        if !input.left || !input.focused {
            self.picker_drag = 0;
        }
    }

    pub fn fields<'a>(&'a mut self, input: &'a Input, edits: &'a mut EditFrame) -> Fields<'a> {
        Fields {
            editor: self,
            input,
            edits,
        }
    }

    pub fn name(ui: &mut Ui<'_>, edits: &mut EditFrame, id: u64, name: &mut String) {
        ui.key(id, |ui| {
            caption(ui, "Name");
            let answer = ui
                .text_input(name)
                .w_fill()
                .small()
                .placeholder("Unnamed object")
                .aria_label("Object name")
                .response();
            if answer.submitted() {
                ui.clear_focus();
            }
            edits.record(
                id,
                answer.focused() && !answer.submitted(),
                answer.changed(),
                false,
            );
        });
    }
}

impl Fields<'_> {
    pub fn scalar(&mut self, ui: &mut Ui<'_>, id: u64, label: &str, value: &mut f32, spec: Number) {
        caption(ui, label);
        self.field(ui, id, label, None, value, spec);
    }

    pub fn triple(
        &mut self,
        ui: &mut Ui<'_>,
        group: FieldGroup<'_>,
        values: &mut [f32; 3],
        spec: Number,
        width: f32,
    ) {
        caption(ui, group.label);
        self.components(
            ui,
            Components {
                group,
                axes: ["X", "Y", "Z"],
                number: spec,
            },
            values,
            width,
        );
    }

    fn components(
        &mut self,
        ui: &mut Ui<'_>,
        components: Components<'_>,
        values: &mut [f32; 3],
        width: f32,
    ) {
        let Components {
            group,
            axes,
            number,
        } = components;
        // The scroll container's measured content box excludes its padding and scrollbar.
        // Cap the first pass with the panel's width hint until CPUI measures the box.
        let available = ui.available_width().min(width);
        let inline = available >= 226.0;
        let cell_width = if inline {
            ((available - 2.0 * COMPONENT_GAP) / 3.0).floor()
        } else {
            available
        };
        let style = if inline {
            Style::row().gap(COMPONENT_GAP)
        } else {
            Style::column().gap(4)
        };
        ui.container(style.w_fill()).children(|ui| {
            for (i, (axis, value)) in axes.into_iter().zip(values).enumerate() {
                self.field(
                    ui,
                    group.id(i as u64),
                    &format!("{} {axis}", group.label),
                    Some(AxisCell {
                        label: axis,
                        width: cell_width,
                    }),
                    value,
                    number,
                );
            }
        });
    }

    pub fn color(
        &mut self,
        ui: &mut Ui<'_>,
        group: FieldGroup<'_>,
        values: &mut [f32; 3],
        width: f32,
    ) {
        let id = group.id(0);
        let label = group.label;
        ui.key(id, |ui| {
            ui.row()
                .w_fill()
                .items_center()
                .justify_between()
                .gap(6)
                .children(|ui| {
                    ui.text(label).text_sm().muted();
                    // The picker is SDR; numeric RGB channels below preserve full HDR
                    // precision and no existing value is changed by opening the picker.
                    let [r, g, b] = values.map(|v| v.clamp(0.0, 1.0));
                    let mut color = Color { r, g, b, a: 1.0 };
                    let pick = ui.color_picker(&mut color).aria_label(label).response();
                    if pick.changed() {
                        *values = [color.r, color.g, color.b];
                        if self.input.focused && self.input.left && !pick.pressed() {
                            self.editor.picker_drag = id;
                        }
                    }
                    let drag = self.editor.picker_drag == id;
                    self.edits.record(id, drag, pick.changed(), drag);
                });
        });
        self.components(
            ui,
            Components {
                group: FieldGroup {
                    first: group.first + 1,
                    ..group
                },
                axes: ["R", "G", "B"],
                number: Number::new(0.0, f32::MAX, 0.005, 3),
            },
            values,
            width,
        );
    }

    fn field(
        &mut self,
        ui: &mut Ui<'_>,
        id: u64,
        label: &str,
        axis: Option<AxisCell>,
        value: &mut f32,
        spec: Number,
    ) {
        ui.key(id, |ui| {
            ui.row()
                .w(axis.map_or(Sizing::FILL, |cell| Sizing::Fixed(cell.width)))
                .items_center()
                .gap(AXIS_FIELD_GAP)
                .children(|ui| {
                    let grip = match axis {
                        Some(cell) => ui
                            .button(cell.label)
                            .ghost()
                            .small()
                            .w(cell.grip_width())
                            .tab_stop(false)
                            .aria_label(label)
                            .response(),
                        None => ui
                            .button(label)
                            .icon(IconName::GripVertical)
                            .icon_only()
                            .ghost()
                            .small()
                            .w(26)
                            .tab_stop(false)
                            .tooltip("Drag to adjust, or type a value in the field")
                            .response(),
                    };
                    if grip.hovered() || grip.pressed() {
                        ui.set_cursor(CursorIcon::ResizeHorizontal);
                    }
                    ui.grab(&grip);
                    let before = *value;
                    let x = ui
                        .pointer()
                        .map_or(self.input.x / dpi(self.input), |point| point.0);
                    let dragged = self.scrub(x, grip, id, value, spec);
                    let field = ui
                        .number_input(value, spec.min..=spec.max)
                        .step(spec.step)
                        .decimals(spec.digits)
                        .small()
                        .w(axis.map_or(Sizing::FILL, |cell| Sizing::Fixed(cell.input_width())))
                        .no_steppers()
                        .aria_label(label)
                        .response();
                    if field.submitted() {
                        ui.clear_focus();
                    }
                    self.edits.record(
                        id,
                        dragged || (field.focused() && !field.submitted()),
                        *value != before,
                        dragged && *value != before,
                    );
                });
        });
    }

    fn scrub(&mut self, x: f32, grip: Response, id: u64, value: &mut f32, spec: Number) -> bool {
        let input = self.input;
        let held = grip.pressed() && input.left;
        let released = grip.released() && input.released && !input.left;
        if !input.focused || (held && !x.is_finite()) {
            return false;
        }
        let drag = match self.editor.grip {
            Some(Grip::Finishing(drag)) if released && drag.id == id => {
                self.editor.grip = None;
                drag
            }
            Some(Grip::Held(drag)) if held && drag.id == id => drag,
            _ if held => {
                let drag = Drag {
                    id,
                    start_x: x,
                    start_value: *value,
                };
                self.editor.grip = Some(Grip::Held(drag));
                drag
            }
            _ => return false,
        };
        // The absolute starting point is important: CPUI may declare the
        // widgets multiple times without consuming a new input frame.
        if let Some(next) = drag.at(x, spec) {
            *value = next;
        }
        held
    }
}

pub(super) fn integer(
    ui: &mut Ui<'_>,
    edits: &mut EditFrame,
    id: u64,
    label: &str,
    value: &mut i32,
    range: RangeInclusive<i32>,
    slider: bool,
) {
    ui.key(id, |ui| {
        caption(ui, label);
        ui.row().w_fill().items_center().gap(8).children(|ui| {
            let drag = if slider {
                let reply = ui
                    .slider(value, range.clone())
                    .step(1)
                    .min_h(26)
                    .w_fill()
                    .aria_label(label)
                    .response();
                edits.record(id, reply.pressed(), reply.changed(), reply.pressed());
                reply.pressed()
            } else {
                false
            };
            let field = ui
                .number_input(value, range)
                .step(1)
                .small()
                .when(slider, |n| n.no_steppers().w(53))
                .when(!slider, |n| n.w_fill())
                .aria_label(label)
                .response();
            if field.submitted() {
                ui.clear_focus();
            }
            edits.record(
                id,
                drag || (field.focused() && !field.submitted()),
                field.changed(),
                false,
            );
        });
    });
}

#[cfg(test)]
mod tests {
    use super::*;
    use cpui::accesskit::{Rect, Role};

    struct AxisFixture {
        width: f32,
        editor: Editors,
        position: [f32; 3],
        rgb: [f32; 3],
    }

    impl cpui::App for AxisFixture {
        fn ui(&mut self, ui: &mut Ui<'_>) {
            ui.with_theme(super::super::workbench::theme(), |ui| {
                ui.scroll()
                    .w(self.width)
                    .h(330)
                    .px(10)
                    .gap(6)
                    .scrollbar_gutter()
                    .children(|ui| {
                        let mut edits = EditFrame::default();
                        let input = Input::default();
                        let mut fields = self.editor.fields(&input, &mut edits);
                        fields.triple(
                            ui,
                            FieldGroup::new([1, 0, 0], 10, "World position"),
                            &mut self.position,
                            Number::position(0.01, 3),
                            self.width - 25.0,
                        );
                        fields.color(
                            ui,
                            FieldGroup::new([1, 0, 0], 20, "Base color"),
                            &mut self.rgb,
                            self.width - 25.0,
                        );
                    });
            });
        }
    }

    #[test]
    fn xyz_and_rgb_use_disjoint_and_unclipped_bounds_at_each_width() {
        for (physical, scale, width, inline) in [
            ((1440, 860), 2.0, 266.0, true),
            ((1150, 520), 1.0, 330.0, true),
            ((760, 640), 1.5, 225.0, false),
        ] {
            let mut context = cpui::Context::new(super::super::workbench::theme());
            let mut target = cpui::Offscreen::new_physical(physical.0, physical.1, scale).unwrap();
            let mut app = AxisFixture {
                width,
                editor: Editors::default(),
                position: [0.0; 3],
                rgb: [0.25, 0.5, 0.75],
            };
            context.frame(&mut target, &mut app);
            let accessibility = context.accessibility();
            let bounds = |role, label: &str| -> Rect {
                accessibility
                    .nodes
                    .iter()
                    .find_map(|(_, node)| {
                        (node.role() == role && node.label() == Some(label))
                            .then(|| node.bounds())
                            .flatten()
                    })
                    .unwrap_or_else(|| panic!("missing {role:?} {label} at {width}px"))
            };

            for (group, axes) in [
                ("World position", ["X", "Y", "Z"]),
                ("Base color", ["R", "G", "B"]),
            ] {
                let mut previous: Option<Rect> = None;
                let mut numeric_width: Option<f64> = None;
                for axis in axes {
                    let label = format!("{group} {axis}");
                    let grip = bounds(Role::Button, &label);
                    let input = bounds(Role::SpinButton, &label);
                    let field_width = input.x1 - input.x0;
                    assert!(grip.x1 - grip.x0 >= 22.0, "{label}: {grip:?}");
                    assert!(grip.x1 + 1.0 <= input.x0, "{label}: {grip:?} {input:?}");
                    assert!(field_width >= 44.0, "{label}: {input:?}");
                    assert!(input.x1 <= f64::from(width - 10.0), "{label}: {input:?}");
                    if let Some(expected) = numeric_width {
                        assert!((field_width - expected).abs() <= 1.0, "{label}: {input:?}");
                    }
                    numeric_width = Some(field_width);
                    if let Some(previous) = previous {
                        if inline {
                            assert!(
                                previous.x1 + 1.0 <= grip.x0,
                                "{label}: {previous:?} {grip:?}"
                            );
                            assert!((previous.y0 - input.y0).abs() <= 1.0);
                        } else {
                            assert!(
                                previous.y1 + 1.0 <= input.y0,
                                "{label}: {previous:?} {input:?}"
                            );
                            assert!((previous.x0 - input.x0).abs() <= 1.0);
                        }
                    }
                    previous = Some(input);
                }
            }
        }
    }

    #[test]
    fn scrubbing_is_anchored_and_clamped() {
        let drag = Drag {
            id: 9,
            start_x: 100.0,
            start_value: 0.5,
        };
        let spec = Number::new(0.0, 1.0, 0.01, 2);
        assert_eq!(drag.at(100.0, spec), Some(0.5));
        assert_eq!(drag.at(120.0, spec), Some(0.7));
        assert_eq!(drag.at(120.0, spec), Some(0.7));
        assert_eq!(drag.at(10_000.0, spec), Some(1.0));
        assert_eq!(drag.at(-10_000.0, spec), Some(0.0));
        assert_eq!(drag.at(f32::INFINITY, spec), None);
    }

    #[test]
    fn release_anchor_survives_layout_passes_but_not_a_new_hold_or_focus_loss() {
        let drag = Drag {
            id: 9,
            start_x: 100.0,
            start_value: 0.5,
        };
        let mut editor = Editors {
            grip: Some(Grip::Held(drag)),
            ..Editors::default()
        };
        let release = Input {
            focused: true,
            released: true,
            ..Input::default()
        };
        editor.begin(&release);
        editor.begin(&release);
        assert!(matches!(editor.grip, Some(Grip::Finishing(d)) if d.id == drag.id));

        // The original grip may not have been drawn while the button was released.
        let press = Input {
            focused: true,
            left: true,
            pressed: true,
            ..Input::default()
        };
        editor.begin(&press);
        assert!(editor.grip.is_none());
        editor.grip = Some(Grip::Held(drag));
        editor.begin(&press);
        assert!(matches!(editor.grip, Some(Grip::Held(d)) if d.start_x == drag.start_x));

        editor.begin(&Input {
            released: true,
            ..Input::default()
        });
        assert!(editor.grip.is_none());
    }

    #[test]
    fn history_distinguishes_text_drag_and_release_without_erasing_an_earlier_pass() {
        let id = control_id([42, 9, 1], 5);
        assert_ne!(id, 0);
        assert_ne!(id, control_id([43, 9, 1], 5));
        assert_ne!(id, control_id([42, 10, 1], 5));
        assert_ne!(id, control_id([42, 9, 2], 5));
        assert_ne!(id, control_id([42, 9, 1], 6));

        let mut commands = Commands::default();
        let mut edit = EditFrame::default();
        edit.record(id, true, true, false);
        edit.apply(&mut commands);
        assert_eq!(
            (commands.gesture, commands.active, commands.motion),
            (id, id, false)
        );

        let mut commands = Commands::default();
        let mut edit = EditFrame::default();
        edit.record(id, true, true, true);
        edit.apply(&mut commands);
        let mut replay = EditFrame::default();
        replay.record(id, true, false, false);
        replay.apply(&mut commands);
        assert_eq!(
            (commands.gesture, commands.active, commands.motion),
            (id, id, true)
        );

        let mut released = Commands::default();
        EditFrame::default().apply(&mut released);
        assert_eq!(
            (released.gesture, released.active, released.motion),
            (0, 0, false)
        );
    }
}
