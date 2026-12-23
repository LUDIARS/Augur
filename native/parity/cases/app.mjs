// Entry point: dispatch, usage text, exit codes for mistakes made before any command runs.
const usage = (name, argv, extra = {}) => ({ name, argv, setup: (box) => box.repository(), ...extra });

export const ported = true; // every case below matches in the C++ edition; CI checks it

export default [
  usage("no command prints usage", []),
  usage("help prints usage", ["help"]),
  usage("--help prints usage for any command", ["plan", "--help"]),
  usage("unknown command", ["zzz"]),
  usage("missing flag value", ["plan", "--kind"]),
  usage("flag value may not look like a flag", ["plan", "--kind", "--json"]),
  usage("repeated flag", ["plan", "--kind", "bug_fix", "--kind", "refactor"]),
  usage("unknown tests verb", ["tests", "zzz"]),
  usage("tests without a verb", ["tests"]),
  usage("unknown contracts verb", ["contracts", "zzz"]),
  usage("unknown option", ["tests", "list", "--nope", "x"]),
  usage("two unknown options", ["tests", "list", "--nope", "x", "--bad", "y"]),
];
