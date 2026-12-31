# Fri915 Agent Guidelines

* Keep the README presentable and assume it will be seen by potential contributors and users who may not be familiar with the project. Do not use it as a devlog to paste whatever in; create a `PLAN.md` for that, and do not check it into Git unless asked. When editing the README, assume users who are not tech-savvy will be reading it.
* Write code that is maintainable, documented, and follows the principles of good software engineering. Do not take shortcuts or make assumptions unless hardware limitations warrant them.
* Comments should be the documentation, not just the code itself. Avoid comments that merely restate what the code does; explain why it is doing it and the logic behind it. Do not leave programmers guessing what a large uncommented file does.
* Do not rush comments. Keep them natural and human-readable in formal, plain English, and do not make everything a tagline. Ensure the Oxford comma is used.
  * Avoid: `// What Apply would do. Why: it cannot`
  * Prefer: `// Gathers pending changes from all tabs into *c. Sets *Why to an error message if the changes cannot be applied (or NULL if valid), and returns the type of change to apply.`
* Keep user-facing UX/UI text and elements presentable, brief, and standard. Avoid phrasing like "This computer cannot do it"; instead, opt for "Your system does not support this option." You are not writing a tech demo—you are writing a product.
* In commits, always cite where external code, formulas, or tables were taken from, and ensure licenses are compatible. Never use incompatible code. The KMD, control panel, and common headers are MS-PL; `mesa-fri915` is MIT. Linux 2.6.39 `drivers/gpu/drm/i915/` is mostly MIT (preserve its copyright and MIT notice when adapting tables or formulas), while `intel-gtt.c` is GPL (hardware reference only—never copy code).
* Older versions of Linux are preferable for reference, given newer versions have complicated guards everywhere that make analyzing older GPU generations without public documentation more difficult. If the user is unaware, suggest Linux 2.6.39 as the current project standard.
* Keep kernel-mode code (`kmd/`) strictly integer-only: do not use floating-point math or SIMD in the KMD. If you have a good reason to do so, ask the user before overriding.
* Always bound VidPN/display loops by `PipeCount` and `ChildCount()`, never `MAX_VIEWS` or `MAX_CHILDREN`, so single-output and single-pipe hardware stays working.
* Commit titles should have the fix named, not the end result (no "8.14.1.63: Toshiba NB255 has brightness now," but rather "8.14.1.63: Implement brightness control"). Put the end result in the body (where GitHub requires the users to press `...` to display) instead.
* When bumping the driver version, keep `common/igfx_version.h` and `<TimeStamp>` in `kmd/igfxkmd.vcxproj` in sync.
