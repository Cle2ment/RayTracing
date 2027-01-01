use cpui::{Color, IconName, Rect, Response, Style, Theme, Ui};

use crate::ffi::{Canvas, Input};

pub(super) const SHELL: Color = Color::hex(0x171b21);
pub(super) const PANEL: Color = Color::hex(0x1e242d);
pub(super) const FIELD: Color = Color::hex(0x272f3b);
pub(super) const RULE: Color = Color::hex(0x343f4d);
pub(super) const TEXT: Color = Color::hex(0xe9edf2);
pub(super) const MUTED: Color = Color::hex(0xa6b3c4);
pub(super) const ACCENT: Color = Color::hex(0x8ee6cb);
pub(super) const BUSY: Color = Color::hex(0xf4c681);
pub(super) const ERROR: Color = Color::hex(0xffb0a8);
pub(super) const ERROR_BG: Color = Color::hex(0x33232a);

pub(super) fn theme() -> Theme {
    Theme {
        background: SHELL,
        foreground: TEXT,
        surface: FIELD,
        muted: Color::hex(0x303c4b),
        muted_foreground: MUTED,
        border: RULE,
        border_strong: Color::hex(0x54647a),
        accent: ACCENT,
        accent_hover: Color::hex(0xb6f2de),
        accent_active: Color::hex(0x66c9af),
        accent_foreground: Color::hex(0x102823),
        secondary: FIELD,
        secondary_foreground: TEXT,
        ring: ACCENT.alpha(0.64),
        selection: ACCENT.alpha(0.27),
        warning: BUSY,
        danger: ERROR,
        tooltip: Color::hex(0x101318),
        tooltip_foreground: TEXT,
        font_size: 13.0,
        font_size_sm: 11.0,
        font_size_heading: 15.0,
        font_size_title: 22.0,
        radius: 5.0,
        radius_sm: 3.0,
        radius_lg: 7.0,
        control_height: 29.0,
        control_height_sm: 26.0,
        row_height: 27.0,
        spacing: 6.0,
        motion: 0.12,
        ..Theme::dark()
    }
}

#[derive(Clone, Copy)]
pub(super) struct Frame {
    pub size: Rect,
    pub head: Rect,
    pub tabs: Rect,
    pub error: Rect,
    pub body: Rect,
    pub foot: Rect,
}

impl Frame {
    pub fn new(ui: &Ui<'_>, tabs: bool, error: bool) -> Self {
        let (w, h) = ui.window_size();
        Self::at(w, h, tabs, error)
    }

    fn at(w: f32, h: f32, tabs: bool, error: bool) -> Self {
        let head = 44.0_f32.min(h);
        let foot = 25.0_f32.min((h - head).max(0.0));
        let mut remaining = h - head - foot;
        let tabs_h = if tabs { remaining.min(35.0) } else { 0.0 };
        remaining -= tabs_h;
        // Keep the console docked and scroll its message, rather than covering
        // the live scene. Reserve the majority of short windows for the body.
        let error_h = if error {
            (remaining * 0.28).clamp(0.0, 114.0)
        } else {
            0.0
        };
        let body_h = remaining - error_h;
        Self {
            size: Rect::new(0.0, 0.0, w, h),
            head: Rect::new(0.0, 0.0, w, head),
            tabs: Rect::new(0.0, head, w, tabs_h),
            error: Rect::new(0.0, head + tabs_h + body_h, w, error_h),
            body: Rect::new(0.0, head + tabs_h, w, body_h),
            foot: Rect::new(0.0, h - foot, w, foot),
        }
    }
}

pub(super) fn at(style: Style, rect: Rect) -> Style {
    style
        .absolute()
        .left(rect.x)
        .top(rect.y)
        .w(rect.w)
        .h(rect.h)
}

pub(super) fn title(ui: &mut Ui<'_>, text: &str, aside: &str) {
    ui.row()
        .w_fill()
        .items_center()
        .gap(8)
        .justify_between()
        .children(|ui| {
            ui.text(text).text_size(14).font_semibold();
            ui.text(aside).text_sm().muted().truncate();
        });
}

pub(super) fn mono(ui: &mut Ui<'_>, text: &str, color: Color) {
    ui.text(text)
        .mono()
        .text_sm()
        .tabular_nums(true)
        .text_color(color)
        .truncate();
}

pub(super) fn caption(ui: &mut Ui<'_>, text: &str) {
    ui.text(text).text_sm().muted().w_fill();
}

pub(super) fn section(ui: &mut Ui<'_>, label: &str) {
    ui.column().w_fill().py(3).gap(6).children(|ui| {
        ui.container(Style::default().w_fill().h(1).bg(RULE))
            .children(|_| {});
        ui.text(label).text_size(13).font_semibold();
    });
}

pub(super) fn brand(ui: &mut Ui<'_>, name: &str, full: bool) {
    ui.row().items_center().gap(8).children(|ui| {
        ui.canvas(27, 27).pointer_events_none().paint(|p| {
            p.rounded(Rect::new(0.0, 0.0, 27.0, 27.0), 6.0, Color::hex(0x24463f));
            p.icon(IconName::Cube, Rect::new(5.5, 5.5, 16.0, 16.0), ACCENT);
        });
        if full {
            ui.text(name)
                .text_size(17)
                .font_semibold()
                .letter_spacing(-0.28);
        }
    });
}

pub(super) fn tabs(ui: &mut Ui<'_>, rect: Rect, selected: &mut usize, labels: &[&str]) {
    if rect.h <= 0.0 {
        return;
    }
    ui.container(at(
        Style::row()
            .px(8)
            .items_center()
            .bg(PANEL)
            .border_b(1, RULE),
        rect,
    ))
    .children(|ui| {
        ui.segmented(selected)
            .aria_label("Workspace panels")
            .small()
            .w_fill()
            .children(|group| {
                for (i, label) in labels.iter().enumerate() {
                    group.item(i, label);
                }
            });
    });
}

pub(super) fn status(ui: &mut Ui<'_>, rect: Rect, tone: Color, label: &str, detail: &str) {
    ui.container(at(
        Style::row()
            .gap(8)
            .px(12)
            .items_center()
            .bg(SHELL)
            .border_t(1, RULE),
        rect,
    ))
    .children(|ui| {
        ui.canvas(7, 7).pointer_events_none().paint(|p| {
            p.rounded(Rect::new(0.0, 0.0, 7.0, 7.0), 3.5, tone);
        });
        ui.text(label).w_fill().text_sm().truncate();
        if rect.w >= 225.0 && !detail.is_empty() {
            mono(ui, detail, MUTED);
        }
    });
}

pub(super) fn panel_body<R>(
    ui: &mut Ui<'_>,
    rect: Rect,
    name: &str,
    detail: &str,
    right_edge: bool,
    body: impl FnOnce(&mut Ui<'_>, f32, f32) -> R,
) -> R {
    let inner = (rect.w - 25.0).max(0.0);
    let header = rect.h.min(37.0);
    let height = (rect.h - header).max(0.0);
    let style = Style::column()
        .bg(PANEL)
        .overflow_hidden()
        .when(right_edge, |s| s.border_r(1, RULE))
        .when(!right_edge, |s| s.border_l(1, RULE));
    ui.container(at(style, rect)).children(|ui| {
        ui.container(
            Style::row()
                .w_fill()
                .h(header)
                .items_center()
                .px(12)
                .border_b(1, RULE),
        )
        .children(|ui| title(ui, name, detail));
        body(ui, inner, height)
    })
}

pub(super) fn stage(ui: &mut Ui<'_>, rect: Rect, name: &str, detail: &str, hint: &str) -> Rect {
    let top = rect.h.min(34.0);
    let bottom = if hint.is_empty() || rect.h < 112.0 {
        0.0
    } else {
        25.0
    };
    ui.container(at(
        Style::row()
            .px(12)
            .items_center()
            .bg(PANEL)
            .border_b(1, RULE),
        Rect::new(rect.x, rect.y, rect.w, top),
    ))
    .children(|ui| title(ui, name, detail));
    if bottom > 0.0 {
        ui.container(at(
            Style::row()
                .px(12)
                .items_center()
                .bg(PANEL)
                .border_t(1, RULE),
            Rect::new(rect.x, rect.bottom() - bottom, rect.w, bottom),
        ))
        .children(|ui| {
            ui.text(hint).w_fill().text_sm().muted().truncate();
        });
    }
    Rect::new(
        rect.x,
        rect.y + top,
        rect.w,
        (rect.h - top - bottom).max(0.0),
    )
}

pub(super) fn scene_surface(ui: &mut Ui<'_>, rect: Rect) -> Response {
    ui.container(at(Style::column(), rect))
        .children(|ui| ui.canvas(rect.w, rect.h).paint(|_| {}))
}

pub(super) fn canvas(rect: Rect, input: &Input, surface: Response, interactive: bool) -> Canvas {
    let scale = dpi(input);
    // CPUI's hit order includes popups and empty-stage controls. The rect itself
    // is known for this frame, unlike a widget response's previous layout box.
    Canvas {
        x: rect.x,
        y: rect.y,
        width: rect.w,
        height: rect.h,
        hovered: interactive
            && input.focused
            && surface.hovered()
            && rect.w > 0.0
            && rect.h > 0.0
            && rect.contains(input.x / scale, input.y / scale),
        ..Canvas::default()
    }
}

pub(super) fn dpi(input: &Input) -> f32 {
    if input.scale > 0.0 && input.scale.is_finite() {
        input.scale
    } else {
        1.0
    }
}

#[cfg(test)]
mod tests {
    use super::*;

    #[test]
    fn compact_console_and_chrome_never_cover_the_viewport() {
        for (w, h) in [(720., 430.), (1440., 860.), (310., 110.), (80., 32.)] {
            let frame = Frame::at(w, h, true, true);
            assert!(frame.body.h >= 0.0);
            assert_eq!(frame.head.bottom(), frame.tabs.y);
            assert_eq!(frame.tabs.bottom(), frame.body.y);
            assert_eq!(frame.body.bottom(), frame.error.y);
            assert!((frame.error.bottom() - frame.foot.y).abs() < 0.01);
            assert_eq!(frame.foot.bottom(), h);
        }
    }
}
