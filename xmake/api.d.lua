---@meta _
-- Editor-only declarations. Xmake injects its DSL and sandbox extensions at runtime.

function set_project(name) end
function set_version(version) end
function set_xmakever(version) end
function set_defaultmode(mode) end
function includes(...) end
function option(name) end
function option_end() end
function set_default(value) end
function set_values(...) end
function set_showmenu(visible) end
function set_description(text) end
function set_config(name, value) end
---@return string|nil
function get_config(name) end
---@return boolean
function is_plat(...) end
---@return boolean
function is_arch(...) end
---@return boolean
function is_mode(...) end
---@return boolean
function is_config(name, ...) end

function target(name) end
function target_end() end
function rule(name) end
function rule_end() end
function set_kind(kind) end
function set_policy(name, value) end
function set_basename(name) end
function set_languages(...) end
function add_requires(...) end
function add_rules(...) end
function add_packages(...) end
function add_files(...) end
function add_includedirs(...) end
function add_links(...) end
function add_syslinks(...) end
function add_linkdirs(...) end
function add_defines(...) end
function add_deps(...) end
function add_cxflags(...) end
function add_cuflags(...) end
function add_cugencodes(...) end
function on_load(callback) end
function on_build(callback) end
function on_run(callback) end
function before_build(callback) end
function after_build(callback) end
function raise(message, ...) end

---@return boolean
function os.isfile(filename) end
---@return string[]
function os.dirs(pattern) end
---@param options? table
---@return string[]
function os.files(pattern, options) end
---@param options? table
function os.vrunv(program, argv, options) end
---@return string
function os.iorunv(program, argv) end
---@param options? table
function os.execv(program, argv, options) end
---@return string
function os.projectdir() end
---@return string
function os.scriptdir() end
function os.mkdir(directory) end
function os.tryrm(filename) end
---@param options? table
function os.cp(source, destination, options) end
---@return number
function os.mtime(filename) end
---@param s string
---@param delimiter string
---@param options? { plain?: boolean, strict?: boolean, limit?: integer }
---@return string[]
function string.split(s, delimiter, options) end
---@return table
function table.join(...) end
function table.join2(destination, ...) end
---@return boolean
function table.contains(values, value, ...) end

---@class XmakePath
---@overload fun(value: string): XmakePath
---@field join fun(...: string): string
---@field absolute fun(value: string, root?: string): string
---@field splitenv fun(value: string): string[]
---@field directory fun(value: string): string
---@field basename fun(value: string): string
---@field extension fun(value: string): string
path = {}

-- Modules bound by import() in the project rule.
---@overload fun(name: "core.base.option"): { get: fun(key: string): string[]|nil }
---@param name string
---@return table
function import(name) end
---@return { program: string }|nil
function find_tool(name) end
---@class XmakeConfig
---@field builddir fun(): string
---@field filepath fun(): string
config = {}
---@class XmakeProject
---@field targets fun(): table
---@field allfiles fun(): string[]
project = {}
---@class XmakeDepend
---@field on_changed fun(callback: function, options: table)
---@field is_changed fun(info: table, options: table): boolean?
---@field load fun(filename: string): table?
---@field save fun(info: table, filename: string)
depend = {}
---@type { run: fun(name: string, options: table) }
task = {}
---@class XmakeJson
---@field loadfile fun(filename: string): table
---@field savefile fun(filename: string, data: table): boolean
json = {}

---@param filename string
---@param options? table
---@return string?
function io.readfile(filename, options) end
