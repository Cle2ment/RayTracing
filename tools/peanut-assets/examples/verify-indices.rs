//! Compare the actual importer arithmetic with the independent Lean specification.
use std::io::Write;
use std::process::{Command, Stdio};

use anyhow::{Context, Result, ensure};
use peanut_assets::index::rebase;

fn main() -> Result<()> {
    let mut cases = Vec::new();
    for base in [0, 1, 3, 65_535, u32::MAX - 3, u32::MAX] {
        for count in [0, 1, 3, 4, 65_536, u32::MAX] {
            for local in [0, 1, count.saturating_sub(1), count, u32::MAX] {
                cases.push((base, count, local));
            }
        }
    }
    cases.sort_unstable();
    cases.dedup();

    let mut child = Command::new("lake")
        .current_dir(concat!(env!("CARGO_MANIFEST_DIR"), "/../../verification"))
        .args(["env", "lean", "--run", "AssetMain.lean"])
        .stdin(Stdio::piped())
        .stdout(Stdio::piped())
        .spawn()?;
    {
        let mut input = child.stdin.take().context("Lean stdin unavailable")?;
        for (base, count, local) in &cases {
            writeln!(input, "{base} {count} {local}")?;
        }
    }
    let result = child.wait_with_output()?;
    ensure!(result.status.success(), "Lean failed: {}", result.status);
    let answers = String::from_utf8(result.stdout)?;
    ensure!(
        answers.lines().count() == cases.len(),
        "missing or extra answers"
    );
    let mut caught = false;
    for (&(base, count, local), answer) in cases.iter().zip(answers.lines()) {
        let expected = match answer {
            "invalid" => None,
            number => Some(number.parse::<u32>()?),
        };
        let actual = rebase(base, count, local);
        ensure!(
            actual == expected,
            "{base}+{local} (count {count}): {actual:?} != {expected:?}"
        );
        if (base, count, local) == (3, 3, 0) {
            // The second primitive starts at vertex 3. Forgetting the base
            // would alias the first triangle while still passing a bounds check.
            let without_base = Some(local);
            caught = expected == Some(3) && without_base != expected;
        }
    }
    ensure!(caught, "missing-base negative control escaped detection");
    println!(
        "Lean/Rust: {} cases passed; missing base rejected",
        cases.len()
    );
    Ok(())
}
