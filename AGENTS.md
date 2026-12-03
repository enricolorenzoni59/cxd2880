Regole di sviluppo per questo repo

- lavora sempre in TDD
- se fai un errore, proponi di aggiungere una riga in AGENTS.md per aiutarti all'iterazione successiva a non ripeterlo

Aggiunte dopo la sessione PR #12/#18:

- Dopo un force-push o un cambio di base i workflow non si agganciano alla PR: verifica `gh pr checks` e, se vuoto, chiudi e riapri la PR.
- Gli esempi del README devono ripetere le variabili make che non persistono tra invocazioni (es. `KDIR`).
- Quando cambi un gate di coverage, verifica il confine: un gate al 100% deve accettare 100% (`<`, non `<=`).
- Riproduci i bug di packaging sul target reale (es. DKMS 3.0 su Bookworm), non solo dove gira la CI.
- Prima di scrivere file in un worktree, verifica il path con `pwd`.
- Quando una PR base viene mergiata, rebasa subito la PR figlia su `main`: GitHub la ritarghetta, ma i commit della vecchia base creano conflitti.
- Per costruire un pacchetto con lo stamp giusto usa un clone da `git bundle`: il `.git` di un worktree è un puntatore fuori dai mount del container e la versione cade in silenzio su `1.4.1+rebuild.0`. Controlla il nome del `.deb` prima di installarlo.

Aggiunte dopo la sessione v1.1.0:

- Quando sincronizzi `userspace/` su un target Linux escludi `build/` con rsync, oppure esegui `make clean`: gli artefatti macOS rompono il build.
- Non fare unbind di un device DVB mentre un processo lo tiene aperto: il processo va in D-state.
- Su rpi244/rpi251 il servizio TV Docker va fermato con `docker`, non con `pkill`: altrimenti il device resta occupato.
