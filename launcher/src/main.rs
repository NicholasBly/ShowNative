#![windows_subsystem = "windows"]
mod ball;
mod engine;
mod ui;
mod unzip;
mod update;
mod win;

fn main() {
    let args: Vec<String> = std::env::args().skip(1).collect();
    if args.first().is_some_and(|a| a == "--check") {
        let m = engine::inspect();
        println!("{} | {} threads | {} | tuned for {} | usable {}\n{} | {} MB, {} used | Vulkan {} | NVIDIA {}\n{} MB memory | {}", m.cpu, m.threads, m.features, m.march, m.usable, m.gpu, m.vram_mb, m.budget_mb(), m.vulkan, m.nvidia, m.ram_mb, m.compiler);
        return;
    }
    if args.first().is_some_and(|a| a == "--newest") { println!("{}", update::report()); return; }
    if args.first().is_some_and(|a| a == "--build") && args.len() >= 3 {
        let m = engine::inspect();
        let order = engine::Order { folder: args[1].clone().into(), output: args[2].clone().into(), march: args.get(3).cloned().unwrap_or(m.march.clone()), threads: args.get(4).and_then(|t| t.parse().ok()).unwrap_or(m.threads), amd: m.amd };
        let progress = engine::Progress::default();
        let started = std::time::Instant::now();
        std::thread::scope(|scope| {
            scope.spawn(|| engine::build(&order, &progress));
            loop {
                std::thread::sleep(std::time::Duration::from_secs(5));
                let show: Vec<String> = (0..4).map(|i| format!("{}/{}", progress.done[i].load(std::sync::atomic::Ordering::Relaxed), progress.total[i].load(std::sync::atomic::Ordering::Relaxed))).collect();
                println!("{:4.0} s  {}", started.elapsed().as_secs_f32(), show.join("  "));
                if let Some(result) = progress.result.lock().unwrap().as_ref() { println!("{result:?} {}", progress.note.lock().unwrap()); break; }
            }
        });
        return;
    }
    if args.first().is_some_and(|a| a == "--compile") && args.len() == 3 {
        // --compile <processor> <file>: only the graphics library, for packaging
        let threads = std::env::var("RECOMP_THREADS").ok().and_then(|t| t.parse().ok()).or_else(|| std::thread::available_parallelism().map(|n| n.get()).ok()).unwrap_or(4);
        let order = engine::Order { folder: Default::default(), output: Default::default(), march: args[1].clone(), threads, amd: true };
        match engine::compile_only(&order, std::path::Path::new(&args[2])) {
            Ok(()) => println!("compiled for {}", args[1]),
            Err(error) => { println!("{error}"); std::process::exit(1); }
        }
        return;
    }
    if args.first().is_some_and(|a| a == "--icon") && args.len() == 2 { ui::icon(&args[1]); }
    else if args.first().is_some_and(|a| a == "--picture") && args.len() >= 3 {
        // --picture <file> <page> [folder] [scale]
        let mut app = ui::App::new();
        app.page = match args[2].as_str() { "building" => ui::Page::Building, "ready" | "update" | "loading" => ui::Page::Ready, _ => ui::Page::Setup };
        if args[2] != "empty" { *app.machine.lock().unwrap() = Some(engine::inspect()); }
        if let Some(folder) = args.get(3).filter(|f| !f.is_empty()) { app.folder = Some(folder.into()); }
        if app.page == ui::Page::Building {
            for (i, (done, total)) in [(113079, 113079), (62, 100), (131, 244), (0, 0)].into_iter().enumerate() { app.progress.done[i].store(done, std::sync::atomic::Ordering::Relaxed); app.progress.total[i].store(total, std::sync::atomic::Ordering::Relaxed); }
            *app.progress.state.lock().unwrap() = [engine::State::Done, engine::State::Running, engine::State::Running, engine::State::Waiting];
        }
        match args[2].as_str() { "update" => app.offer("0.4.0", "- Faster crowds\n- A new option in the menu"), "loading" => app.offer("", ""), "problem" => app.update.set(update::News::Problem(args.get(5).cloned().unwrap_or_default())), _ => {} }
        ui::picture(&args[1], &mut app, args.get(4).and_then(|s| s.parse().ok()).unwrap_or(1.0)).unwrap();
    }
    else if args.is_empty() || args[0] == "--updated" { ui::run(!args.is_empty()).unwrap(); }
}
