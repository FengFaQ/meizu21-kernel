def _insert_unique(files, file):
    current = files.get(file.basename)
    if current == None:
        files[file.basename] = file
    elif current.path != file.path:
        fail("duplicate output basename {}: {} and {}".format(
            file.basename,
            current.short_path,
            file.short_path,
        ))

def _ordered_files(files):
    return [files[name] for name in sorted(files.keys())]

def _select_kernel_modules_impl(ctx):
    modules = {}
    excluded = {name: True for name in ctx.attr.excluded_basenames}
    for target in ctx.attr.srcs:
        for file in target[DefaultInfo].files.to_list():
            if file.extension == "ko" and file.basename not in excluded:
                _insert_unique(modules, file)

    return DefaultInfo(files = depset(_ordered_files(modules)))

select_kernel_modules = rule(
    implementation = _select_kernel_modules_impl,
    attrs = {
        "excluded_basenames": attr.string_list(),
        "srcs": attr.label_list(mandatory = True),
    },
)

def _select_named_files_impl(ctx):
    requested = {name: True for name in ctx.attr.basenames}
    selected = {}
    for target in ctx.attr.srcs:
        for file in target[DefaultInfo].files.to_list():
            if file.basename in requested:
                _insert_unique(selected, file)

    missing = [
        name
        for name in ctx.attr.basenames
        if name not in selected
    ]
    if missing:
        fail("missing base artifacts: {}".format(", ".join(sorted(missing))))

    return DefaultInfo(files = depset(_ordered_files(selected)))

select_named_files = rule(
    implementation = _select_named_files_impl,
    attrs = {
        "basenames": attr.string_list(mandatory = True),
        "srcs": attr.label_list(mandatory = True),
    },
)
