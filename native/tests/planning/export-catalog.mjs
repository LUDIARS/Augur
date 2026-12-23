#!/usr/bin/env node
// Writes data/catalog.json from the Node edition's catalog, for test_catalog.cpp to compare with.
// Run it after changing src/catalog: node native/tests/planning/export-catalog.mjs
import { writeFileSync } from "node:fs";
import { allEntries } from "../../../src/catalog/index.ts";

writeFileSync(new URL("./data/catalog.json", import.meta.url), `${JSON.stringify(allEntries, null, 1)}\n`);
