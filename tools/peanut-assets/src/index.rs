/// Translate a primitive-local vertex into a mesh-wide u32 vertex index.
/// The complete vertex range must fit, even if this particular index would fit alone.
pub fn rebase(base: u32, count: u32, local: u32) -> Option<u32> {
    base.checked_add(count)?;
    (local < count).then(|| base + local)
}
