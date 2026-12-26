// Pin Galaxy Companion and USB Gadgets to the task manager (runs once per user)
var add = ["applications:io.github.agcarbajo.GalaxyCompanion.KDE.desktop",
           "applications:org.gts7xl.Gadget.desktop"];
panels().forEach(function (p) {
    p.widgets().forEach(function (w) {
        if (w.type != "org.kde.plasma.icontasks" && w.type != "org.kde.plasma.taskmanager")
            return;
        w.currentConfigGroup = ["General"];
        var l = w.readConfig("launchers", "");
        if (typeof l == "string")
            l = l ? l.split(",") : [];
        add.forEach(function (a) {
            if (l.indexOf(a) < 0)
                l.push(a);
        });
        w.writeConfig("launchers", l);
    });
});
