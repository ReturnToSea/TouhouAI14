// Ghidra headless post-script: decompiles all of th14.exe and lists what's needed to search it.
// arg0 = output directory.
//
// Writes:
//   functions.csv  address, name, size, callers, callees
//   decomp_all.c   decompiled C for every function
//   asm_all.txt    every instruction, grouped by function
//   globals.csv    every data address the code references, with read/write counts
//   strings.csv    every defined string and the functions that use it
//
// The output contains decompiled game code, so it must stay out of the repo.
// @category Touhou
import java.io.*;
import java.nio.charset.StandardCharsets;
import java.util.*;

import ghidra.app.decompiler.*;
import ghidra.app.script.GhidraScript;
import ghidra.program.model.address.*;
import ghidra.program.model.listing.*;
import ghidra.program.model.mem.*;
import ghidra.program.model.symbol.*;
import ghidra.util.task.ConsoleTaskMonitor;

public class th14_dump extends GhidraScript {

    private PrintWriter open(String dir, String name) throws IOException {
        return new PrintWriter(new BufferedWriter(new OutputStreamWriter(
                new FileOutputStream(new File(dir, name)), StandardCharsets.UTF_8)));
    }

    private static String csv(String s) {
        return "\"" + s.replace("\"", "\"\"").replace("\r", "\\r").replace("\n", "\\n") + "\"";
    }

    @Override
    public void run() throws Exception {
        String[] args = getScriptArgs();
        if (args.length < 1) {
            throw new IllegalArgumentException("Usage: th14_dump.java <output dir>");
        }
        String out = args[0];
        new File(out).mkdirs();

        FunctionManager fm = currentProgram.getFunctionManager();
        ReferenceManager rm = currentProgram.getReferenceManager();
        Listing listing = currentProgram.getListing();
        Memory memory = currentProgram.getMemory();
        ConsoleTaskMonitor mon = new ConsoleTaskMonitor();

        // The game registers its update callbacks by address, and auto-analysis leaves those as
        // bare labels. Turn every referenced code address outside a function into a function.
        int created = 0;
        for (int pass = 0; pass < 10; pass++) {
            Set<Address> targets = new TreeSet<>();
            ReferenceIterator refs = rm.getReferenceIterator(currentProgram.getMinAddress());
            while (refs.hasNext()) {
                Reference r = refs.next();
                Address to = r.getToAddress();
                MemoryBlock block = to.isMemoryAddress() ? memory.getBlock(to) : null;
                if (block == null || !block.isExecute() || fm.getFunctionContaining(to) != null) {
                    continue;
                }
                // Jumps and branches inside a function are normal, so only pointer-style references count.
                if (r.getReferenceType().isData() || r.getReferenceType().isCall()) {
                    targets.add(to);
                }
            }
            int before = created;
            for (Address a : targets) {
                if (fm.getFunctionContaining(a) != null) {
                    continue;
                }
                if (listing.getInstructionAt(a) == null) {
                    if (listing.getDefinedDataAt(a) != null || !disassemble(a)) {
                        continue;
                    }
                }
                if (createFunction(a, null) != null) {
                    created++;
                }
            }
            analyzeChanges(currentProgram);
            println("pass " + pass + ": " + targets.size() + " candidates, created " + (created - before));
            if (created == before) {
                break;
            }
        }
        println("functions created from references: " + created);

        List<Function> funcs = new ArrayList<>();
        for (Function f : fm.getFunctions(true)) {
            funcs.add(f);
        }

        // Functions
        try (PrintWriter w = open(out, "functions.csv")) {
            w.println("addr,name,size,callers,callees,thunk,external");
            for (Function f : funcs) {
                w.printf("%s,%s,%d,%d,%d,%b,%b%n", f.getEntryPoint(), csv(f.getName()),
                        f.getBody().getNumAddresses(), f.getCallingFunctions(mon).size(),
                        f.getCalledFunctions(mon).size(), f.isThunk(), f.isExternal());
            }
        }
        println("functions: " + funcs.size());

        // Data addresses the code references
        Map<Long, int[]> counts = new TreeMap<>();
        Map<Long, Set<String>> users = new HashMap<>();
        for (Function f : funcs) {
            if (f.isExternal()) {
                continue;
            }
            for (Instruction ins : listing.getInstructions(f.getBody(), true)) {
                for (Reference r : ins.getReferencesFrom()) {
                    Address to = r.getToAddress();
                    if (!to.isMemoryAddress()) {
                        continue;
                    }
                    MemoryBlock block = memory.getBlock(to);
                    if (block == null || block.isExecute()) {
                        continue;
                    }
                    long key = to.getOffset();
                    int[] c = counts.computeIfAbsent(key, k -> new int[2]);
                    if (r.getReferenceType().isWrite()) {
                        c[1]++;
                    }
                    if (r.getReferenceType().isRead()) {
                        c[0]++;
                    }
                    users.computeIfAbsent(key, k -> new TreeSet<>()).add(f.getEntryPoint().toString());
                }
            }
        }
        try (PrintWriter w = open(out, "globals.csv")) {
            w.println("addr,block,reads,writes,function_count,functions");
            AddressSpace space = currentProgram.getAddressFactory().getDefaultAddressSpace();
            for (Map.Entry<Long, int[]> e : counts.entrySet()) {
                Address a = space.getAddress(e.getKey());
                Set<String> u = users.get(e.getKey());
                w.printf("%s,%s,%d,%d,%d,%s%n", a, memory.getBlock(a).getName(),
                        e.getValue()[0], e.getValue()[1], u.size(), csv(String.join(" ", u)));
            }
        }
        println("globals: " + counts.size());

        // Strings. Raw bytes are included because Japanese text needs decoding as Shift-JIS later.
        int strings = 0;
        try (PrintWriter w = open(out, "strings.csv")) {
            w.println("addr,value,hex,functions");
            for (Data d : listing.getDefinedData(true)) {
                if (!d.hasStringValue()) {
                    continue;
                }
                Set<String> u = new TreeSet<>();
                for (Reference r : rm.getReferencesTo(d.getAddress())) {
                    Function f = fm.getFunctionContaining(r.getFromAddress());
                    if (f != null) {
                        u.add(f.getEntryPoint().toString());
                    }
                }
                StringBuilder hex = new StringBuilder();
                for (byte b : d.getBytes()) {
                    hex.append(String.format("%02x", b));
                }
                w.printf("%s,%s,%s,%s%n", d.getAddress(), csv(d.getDefaultValueRepresentation()),
                        hex, csv(String.join(" ", u)));
                strings++;
            }
        }
        println("strings: " + strings);

        // Instructions
        try (PrintWriter w = open(out, "asm_all.txt")) {
            for (Function f : funcs) {
                if (f.isExternal()) {
                    continue;
                }
                w.printf("%n==== %s %s%n", f.getEntryPoint(), f.getName());
                for (Instruction ins : listing.getInstructions(f.getBody(), true)) {
                    w.printf("%s  %s%n", ins.getAddress(), ins);
                }
            }
        }
        println("instructions written");

        // Decompiled C
        DecompInterface decompiler = new DecompInterface();
        decompiler.setOptions(new DecompileOptions());
        decompiler.openProgram(currentProgram);
        int failed = 0;
        int done = 0;
        try (PrintWriter w = open(out, "decomp_all.c")) {
            for (Function f : funcs) {
                if (monitor.isCancelled()) {
                    break;
                }
                w.printf("%n/* ==== %s  %s  (size %d) ==== */%n", f.getEntryPoint(), f.getName(),
                        f.getBody().getNumAddresses());
                DecompileResults res = decompiler.decompileFunction(f, 60, mon);
                if (res != null && res.decompileCompleted()) {
                    w.print(res.getDecompiledFunction().getC());
                }
                else {
                    w.println("// decompile failed");
                    failed++;
                }
                done++;
                if (done % 500 == 0) {
                    println("decompiled " + done + " / " + funcs.size());
                }
            }
        }
        decompiler.dispose();
        println("decompiled " + done + ", failed " + failed);
    }
}
