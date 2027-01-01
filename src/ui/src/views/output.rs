use cpui::{Response, Style, Ui};

use super::controls::{EditFrame, control_id};
use super::workbench::{ERROR, caption, section};
use crate::ffi::Studio;

// Match rt::ValidateResolution. Rust also validates text before crossing the bridge.
const MAX_EDGE: u32 = 8_192;
const MAX_PIXELS: u64 = 16_777_216;
type Dimensions = (u32, u32);

const PRESETS: [(Option<Dimensions>, &str); 6] = [
    (Some((800, 600)), "800 × 600"),
    (Some((1_280, 720)), "1280 × 720 (HD)"),
    (Some((1_920, 1_080)), "1920 × 1080 (Full HD)"),
    (Some((2_560, 1_440)), "2560 × 1440 (QHD)"),
    (Some((3_840, 2_160)), "3840 × 2160 (4K UHD)"),
    (Some((2_048, 2_048)), "2048 × 2048 (Square)"),
];

/// The two text buffers are a draft of one project value. Replacing the project or
/// receiving a different committed size resets the draft; typing never writes to Studio.
#[derive(Default)]
pub(super) struct OutputEdit {
    bound: Option<(u64, Dimensions)>,
    width: String,
    height: String,
}

impl OutputEdit {
    pub fn draw(&mut self, ui: &mut Ui<'_>, model: &mut Studio, edits: &mut EditFrame, width: f32) {
        let current = (model.output_width, model.output_height);
        let scope = [model.document, 0, 0];
        let loading = model.loading;
        if self.bound != Some((model.document, current)) {
            self.set_draft(model.document, current);
        }

        section(ui, "Output");
        let mut preset = dimensions(&self.width, &self.height).ok();
        ui.key(control_id(scope, 10), |ui| {
            if ui
                .select(&mut preset, &PRESETS)
                .w_fill()
                .small()
                .placeholder("Choose a preset")
                .aria_label("Output preset")
                .disabled(loading)
                .changed()
                && !loading
                && let Some(size) = preset
                && self.apply(model, size)
            {
                edits.commit(control_id(scope, 10));
            }
        });

        let available = ui.available_width().min(width);
        let inline = available >= 154.0;
        let cell_width = if inline {
            ((available - 8.0) / 2.0).floor()
        } else {
            available
        };
        let style = if inline {
            Style::row()
        } else {
            Style::column()
        };
        let width_id = control_id(scope, 11);
        let height_id = control_id(scope, 12);
        let (w, h) = ui.container(style.w_fill().gap(8)).children(|ui| {
            let w = dimension(
                ui,
                width_id,
                "Width (px)",
                "Output width",
                &mut self.width,
                cell_width,
            );
            let h = dimension(
                ui,
                height_id,
                "Height (px)",
                "Output height",
                &mut self.height,
                cell_width,
            );
            (w, h)
        });

        let parsed = dimensions(&self.width, &self.height);
        let changed = parsed.is_ok_and(|size| size != (model.output_width, model.output_height));
        let apply = ui
            .button("Apply size")
            .small()
            .w_fill()
            .disabled(loading || !changed)
            .clicked();
        if !loading {
            if (apply || w.submitted() || h.submitted())
                && let Ok(size) = parsed
            {
                if self.apply(model, size) {
                    edits.commit(control_id(scope, 13));
                }
                ui.clear_focus();
            } else {
                edits.track_draft(width_id, w.focused());
                edits.track_draft(height_id, h.focused());
            }
        }
        if let Err(message) = parsed {
            ui.text(message).w_fill().text_sm().text_color(ERROR);
        } else {
            caption(ui, "Preview pixels are shown in the status bar.");
        }
    }

    fn set_draft(&mut self, document: u64, size: Dimensions) {
        self.bound = Some((document, size));
        self.width = size.0.to_string();
        self.height = size.1.to_string();
    }

    fn apply(&mut self, model: &mut Studio, size: Dimensions) -> bool {
        if !valid_dimensions(size) {
            return false;
        }
        let changed = (model.output_width, model.output_height) != size;
        (model.output_width, model.output_height) = size;
        self.set_draft(model.document, size);
        changed
    }
}

fn dimension(
    ui: &mut Ui<'_>,
    id: u64,
    caption_text: &str,
    label: &str,
    text: &mut String,
    width: f32,
) -> Response {
    ui.key(id, |ui| {
        ui.column().w(width).gap(4).children(|ui| {
            caption(ui, caption_text);
            ui.text_input(text)
                .small()
                .w(width)
                .aria_label(label)
                .response()
        })
    })
}

fn valid_side(value: u32) -> bool {
    (1..=MAX_EDGE).contains(&value)
}

fn within_pixel_budget((width, height): Dimensions) -> bool {
    u64::from(width) * u64::from(height) <= MAX_PIXELS
}

fn valid_dimensions((width, height): Dimensions) -> bool {
    valid_side(width) && valid_side(height) && within_pixel_budget((width, height))
}

fn dimensions(width: &str, height: &str) -> Result<Dimensions, &'static str> {
    let side = |text: &str| {
        let text = text.trim();
        if !text.bytes().all(|byte| byte.is_ascii_digit()) {
            return None;
        }
        text.parse::<u32>().ok().filter(|&value| valid_side(value))
    };
    let width = side(width).ok_or("Width must be a whole number from 1 to 8192 px.")?;
    let height = side(height).ok_or("Height must be a whole number from 1 to 8192 px.")?;
    let size = (width, height);
    within_pixel_budget(size)
        .then_some(size)
        .ok_or("Width × height must be at most 16,777,216 pixels.")
}

#[cfg(test)]
mod tests {
    use super::*;

    #[test]
    fn exact_dimensions_obey_both_limits_without_rounding_or_overflow() {
        assert_eq!(dimensions(" 8192 ", "2048"), Ok((8192, 2048)));
        assert_eq!(dimensions("1", "8192"), Ok((1, 8192)));
        assert_eq!(dimensions("4096", "4096"), Ok((4096, 4096)));
        for width in ["", "0", "8193", "5.5", "-3", "8e3", "4294967296"] {
            assert!(dimensions(width, "1").is_err(), "{width:?}");
        }
        for (width, height) in [
            ("1", "0"),
            ("5", "8193"),
            ("8192", "2049"),
            ("4097", "4096"),
        ] {
            assert!(dimensions(width, height).is_err(), "{width} × {height}");
        }
        assert!(!valid_dimensions((u32::MAX, u32::MAX)));
        assert!(
            PRESETS
                .iter()
                .all(|(size, _)| size.is_some_and(valid_dimensions))
        );
    }
}
