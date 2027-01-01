use std::panic::{AssertUnwindSafe, catch_unwind};
use std::time::{Duration, Instant};

use cpui::{App, Context, Key, KeyCode, Mods, Offscreen, Shortcut, Theme, Ui};

use crate::{
    ffi::{Canvas, Commands, Demo, Input, KeyEvent, Row, Studio},
    views::Views,
};

pub(crate) struct Frontend {
    context: Context,
    target: Offscreen,
    views: Option<Views>,
    size: (u32, u32, f32),
    epoch: Instant,
    poisoned: bool,
}

// CPUI's App must own its data ('static), even for an offscreen frame. The
// model and scene rows move in and out without copying; only the input snapshot is copied.
struct Frame<S, F> {
    input: Input,
    state: S,
    views: Option<Views>,
    canvas: Canvas,
    view: F,
}

impl<S, F> App for Frame<S, F>
where
    S: 'static,
    F: FnMut(&mut Views, &mut Ui<'_>, &Input, &mut S) -> Canvas + 'static,
{
    fn ui(&mut self, ui: &mut Ui<'_>) {
        if !self.input.focused {
            ui.clear_focus();
        }
        // CPUI can rebuild the view multiple times to settle layout and input.
        if let Some(views) = &mut self.views {
            self.canvas = (self.view)(views, ui, &self.input, &mut self.state);
        }
    }
}

fn guarded<T>(f: impl FnOnce() -> T) -> Result<T, String> {
    catch_unwind(AssertUnwindSafe(f)).map_err(|panic| {
        match panic.downcast::<String>() {
            Ok(message) => format!("CPUI panicked: {message}"),
            Err(panic) => match panic.downcast::<&'static str>() {
                Ok(message) => format!("CPUI panicked: {message}"),
                Err(panic) => {
                    // A custom panic payload may itself panic on drop.
                    std::mem::forget(panic);
                    "CPUI panicked".into()
                }
            },
        }
    })
}

impl Frontend {
    pub(crate) fn new() -> Result<Self, String> {
        guarded(|| {
            Ok(Self {
                context: Context::new(Theme::dark()),
                target: Offscreen::new_physical(0, 0, 1.0)
                    .map_err(|error| format!("CPUI renderer initialization: {error}"))?
                    .transparent(true),
                views: Some(Views::default()),
                size: (0, 0, 1.0),
                epoch: Instant::now(),
                poisoned: false,
            })
        })?
    }

    pub(crate) fn studio(
        &mut self,
        input: &Input,
        model: &mut Studio,
        rows: &mut Vec<Row>,
        commands: &mut Commands,
    ) -> Result<Canvas, String> {
        let mut state = (
            std::mem::take(model),
            std::mem::take(rows),
            std::mem::take(commands),
        );
        let result = self.frame(
            input,
            &mut state,
            |views, ui, input, (model, rows, commands)| {
                views.studio(ui, input, model, rows, commands)
            },
        );
        (*model, *rows, *commands) = state;
        result
    }

    pub(crate) fn spheres(&mut self, input: &Input, model: &mut Demo) -> Result<Canvas, String> {
        self.frame(input, model, |views, ui, input, model| {
            views.spheres(ui, input, model)
        })
    }

    fn frame<S, F>(&mut self, input: &Input, state: &mut S, view: F) -> Result<Canvas, String>
    where
        S: Default + 'static,
        F: FnMut(&mut Views, &mut Ui<'_>, &Input, &mut S) -> Canvas + 'static,
    {
        if self.poisoned {
            return Err("CPUI frontend cannot continue after a panic".into());
        }
        let mut app = Frame {
            input: copy_input(input),
            state: std::mem::take(state),
            views: self.views.take(),
            canvas: Canvas::default(),
            view,
        };
        let result = guarded(|| self.draw(&mut app));
        *state = app.state;
        self.views = app.views;
        match result {
            Ok(result) => result,
            Err(error) => {
                self.poisoned = true;
                Err(error)
            }
        }
    }

    fn draw<S, F>(&mut self, app: &mut Frame<S, F>) -> Result<Canvas, String>
    where
        S: 'static,
        F: FnMut(&mut Views, &mut Ui<'_>, &Input, &mut S) -> Canvas + 'static,
    {
        let input = &app.input;
        let scale = if input.scale.is_finite() && input.scale > 0.0 {
            input.scale
        } else {
            1.0
        };
        let size = (input.width, input.height, scale);
        if size.0 == 0 || size.1 == 0 {
            return Ok(Canvas::default());
        }

        let resized = self.size != size;
        if resized {
            self.target.resize_physical(size.0, size.1, scale);
            let pixels = self.target.snapshot();
            if (pixels.width, pixels.height) != (size.0, size.1) {
                self.size = (0, 0, 1.0);
                return Err(format!(
                    "Unsupported CPUI framebuffer size: {}x{}",
                    size.0, size.1
                ));
            }
            self.size = size;
        }

        if !input.focused {
            // Drop any buffered editing input left over from the previous focus owner.
            self.context.input = cpui::Input::default();
        }
        let zoom = self.context.zoom();
        update_input(&mut self.context.input, input, scale * zoom);
        self.context.input.time = Duration::try_from_secs_f64(input.time)
            .ok()
            .and_then(|elapsed| self.epoch.checked_add(elapsed));

        let output = self.context.frame(&mut self.target, app);
        let mut canvas = std::mem::take(&mut app.canvas);
        let scale = scale * self.context.zoom();
        canvas.x *= scale;
        canvas.y *= scale;
        canvas.width *= scale;
        canvas.height *= scale;
        canvas.hovered &= app.input.focused;
        canvas.damaged = output.drawn && (resized || output.damaged > 0.0);
        canvas.clipboard = output.clipboard.unwrap_or_default();
        Ok(canvas)
    }

    pub(crate) fn pixels(&self) -> &[u32] {
        // CPUI packs 0xAARRGGBB: little-endian BGRA8 premultiplied in sRGB-encoded space.
        if self.poisoned {
            return &[];
        }
        guarded(|| self.target.snapshot().pixels.as_slice()).unwrap_or_default()
    }
}

fn copy_input(input: &Input) -> Input {
    Input {
        width: input.width,
        height: input.height,
        scale: input.scale,
        time: input.time,
        focused: input.focused,
        x: input.x,
        y: input.y,
        dx: input.dx,
        dy: input.dy,
        wheel: input.wheel,
        left: input.left,
        pressed: input.pressed,
        released: input.released,
        right: input.right,
        right_pressed: input.right_pressed,
        right_released: input.right_released,
        mods: input.mods,
        keys: input
            .keys
            .iter()
            .map(|key| KeyEvent {
                key: key.key,
                mods: key.mods,
                action: key.action,
            })
            .collect(),
        text: input.text.clone(),
        paste: input.paste.clone(),
    }
}

fn update_input(target: &mut cpui::Input, input: &Input, scale: f32) {
    target.pointer = (input.focused
        && input.x.is_finite()
        && input.y.is_finite()
        && ((input.x >= 0.0
            && input.y >= 0.0
            && input.x < input.width as f32
            && input.y < input.height as f32)
            || input.left
            || input.released))
        .then_some((input.x / scale, input.y / scale));
    target.pressed = input.focused && input.pressed;
    target.down = input.focused && input.left;
    target.released = input.released;
    target.cancel = !input.focused;
    target.secondary = input.focused && input.right_pressed;
    // GLFW is positive up and reports wheel steps; CPUI is positive down in logical pixels.
    target.scroll = if input.focused && input.wheel.is_finite() {
        -input.wheel * 40.0
    } else {
        0.0
    };
    target.scroll_notches = input.wheel.fract() == 0.0;
    let mods = modifiers(input.mods);
    target.shift = input.focused && mods.shift;
    target.command = input.focused && command(mods);
    if !input.focused {
        return;
    }

    let mut pasted = false;
    for event in &input.keys {
        // GLFW_PRESS and GLFW_REPEAT; CPUI consumes presses, not key-up events.
        if !matches!(event.action, 1 | 2) {
            continue;
        }
        if let Some(key) = glfw_key(event.key) {
            let mods = modifiers(event.mods);
            let shortcut = Shortcut { key, mods };
            if key == KeyCode::Named(Key::Space) {
                // CPUI's push_shortcut synthesizes a space; GLFW already delivers it as text.
                target.shortcuts.push(shortcut);
                if !command(mods) {
                    target.push_key(Key::Space);
                }
            } else {
                target.push_shortcut(shortcut);
                if matches!(key, KeyCode::Char('v')) && command(mods)
                    || matches!(key, KeyCode::Named(Key::Insert))
                        && !cfg!(target_os = "macos")
                        && mods.shift
                        && !mods.ctrl
                {
                    target.push_paste(&input.paste);
                    pasted = true;
                }
            }
        }
    }
    if !pasted && !input.paste.is_empty() {
        target.push_paste(&input.paste);
    }
    target.text.push_str(&input.text);
}

fn command(mods: Mods) -> bool {
    if cfg!(target_os = "macos") {
        mods.cmd
    } else {
        mods.ctrl
    }
}

fn modifiers(glfw: i32) -> Mods {
    Mods {
        shift: glfw & 0x1 != 0,
        ctrl: glfw & 0x2 != 0,
        alt: glfw & 0x4 != 0,
        cmd: glfw & 0x8 != 0,
    }
}

// GLFW key token values cross the bridge; typed Unicode comes from the character callback.
fn glfw_key(key: i32) -> Option<KeyCode> {
    let named = match key {
        32 => Key::Space,
        256 => Key::Escape,
        257 | 335 => Key::Enter,
        258 => Key::Tab,
        259 => Key::Backspace,
        260 => Key::Insert,
        261 => Key::Delete,
        262 => Key::Right,
        263 => Key::Left,
        264 => Key::Down,
        265 => Key::Up,
        266 => Key::PageUp,
        267 => Key::PageDown,
        268 => Key::Home,
        269 => Key::End,
        290 => Key::F1,
        291 => Key::F2,
        292 => Key::F3,
        293 => Key::F4,
        294 => Key::F5,
        295 => Key::F6,
        296 => Key::F7,
        297 => Key::F8,
        298 => Key::F9,
        299 => Key::F10,
        300 => Key::F11,
        301 => Key::F12,
        39 | 44..=57 | 59 | 61 | 65..=93 | 96 => return Some(KeyCode::from(key as u8 as char)),
        320..=329 => return Some(KeyCode::Char((b'0' + (key - 320) as u8) as char)),
        330..=334 => {
            return Some(KeyCode::Char(
                ['.', '/', '*', '-', '+'][(key - 330) as usize],
            ));
        }
        336 => return Some(KeyCode::Char('=')),
        _ => return None,
    };
    Some(KeyCode::Named(named))
}

#[cfg(test)]
mod tests {
    use super::*;
    use cpui::{Color, Rect};

    #[test]
    fn fractional_dpi_and_resize_keep_exact_physical_dimensions() {
        let mut frontend = Frontend::new().unwrap();
        let mut input = Input {
            width: 901,
            height: 160,
            scale: 1.75,
            focused: true,
            ..Default::default()
        };
        let view = |_: &mut Views, _: &mut Ui<'_>, _: &Input, _: &mut ()| Canvas {
            x: 2.0,
            y: 4.0,
            width: 20.0,
            height: 40.0,
            ..Default::default()
        };
        let canvas = frontend.frame(&input, &mut (), view).unwrap();
        assert_eq!(
            (canvas.x, canvas.y, canvas.width, canvas.height),
            (3.5, 7.0, 35.0, 70.0)
        );
        assert_eq!(frontend.pixels().len(), 901 * 160);
        assert!(canvas.damaged);
        assert!(!frontend.frame(&input, &mut (), view).unwrap().damaged);
        input.scale = 1.25;
        assert!(frontend.frame(&input, &mut (), view).unwrap().damaged);
        input.width = 903;
        assert!(frontend.frame(&input, &mut (), view).unwrap().damaged);
        assert_eq!(frontend.pixels().len(), 903 * 160);
    }

    #[test]
    fn maps_input_and_cancels_pointer_on_focus_loss() {
        let mut source = Input {
            width: 120,
            height: 80,
            x: 60.0,
            y: 20.0,
            focused: true,
            left: true,
            pressed: true,
            right_pressed: true,
            wheel: 1.0,
            mods: 1,
            text: "字 ".into(),
            paste: "貼り付け".into(),
            ..Default::default()
        };
        source.keys.push(KeyEvent {
            key: 86,
            mods: if cfg!(target_os = "macos") { 8 } else { 2 },
            action: 1,
        });
        source.keys.push(KeyEvent {
            key: 32,
            mods: 0,
            action: 1,
        });
        source.keys.push(KeyEvent {
            key: 259,
            mods: 0,
            action: 2,
        });
        source.keys.push(KeyEvent {
            key: 257,
            mods: 0,
            action: 0,
        });
        source.keys.push(KeyEvent {
            key: 65,
            mods: if cfg!(target_os = "macos") { 8 } else { 2 },
            action: 1,
        });
        let mut target = cpui::Input::default();
        update_input(&mut target, &source, 2.0);
        assert_eq!(target.pointer, Some((30.0, 10.0)));
        assert!(target.pressed && target.down && target.secondary && target.shift);
        assert_eq!(target.scroll, -40.0);
        assert_eq!(target.keys, [Key::Space, Key::Backspace, Key::SelectAll]);
        assert_eq!(target.text, "貼り付け字 ");
        source.focused = false;
        source.released = true;
        let mut target = cpui::Input::default();
        update_input(&mut target, &source, 2.0);
        assert!(target.cancel && target.released);
        assert!(!target.down && !target.pressed && !target.secondary);
        assert!(target.pointer.is_none() && target.keys.is_empty() && target.text.is_empty());
    }

    #[test]
    fn snapshot_keeps_transparent_pixels_and_premultiplied_channel_order() {
        let mut frontend = Frontend::new().unwrap();
        let input = Input {
            width: 64,
            height: 64,
            scale: 1.0,
            ..Default::default()
        };
        let view = |_: &mut Views, ui: &mut Ui<'_>, _: &Input, _: &mut ()| {
            ui.canvas(24, 24).paint(|p| {
                p.rounded(
                    Rect::new(0.0, 0.0, 16.0, 16.0),
                    0.0,
                    Color::hex(0xc86432).alpha(128.0 / 255.0),
                );
            });
            Canvas::default()
        };
        frontend.frame(&input, &mut (), view).unwrap();
        let pixels = frontend.pixels();
        assert_eq!(pixels[63 * 64 + 63], 0);
        assert!(
            pixels
                .iter()
                .any(|pixel| pixel.to_le_bytes() == [25, 50, 100, 128])
        );
        assert!(!frontend.frame(&input, &mut (), view).unwrap().damaged);
    }

    #[test]
    fn panic_poisoning_returns_an_error_without_exposing_pixels() {
        let mut frontend = Frontend::new().unwrap();
        let input = Input {
            width: 64,
            height: 64,
            ..Default::default()
        };
        let error = frontend
            .frame(&input, &mut (), |_, _, _, _| panic!("view failed"))
            .err()
            .unwrap();
        assert!(error.contains("view failed"));
        assert!(frontend.pixels().is_empty());
        assert!(
            frontend
                .frame(&input, &mut (), |_, _, _, _| Canvas::default())
                .is_err()
        );
    }
}
