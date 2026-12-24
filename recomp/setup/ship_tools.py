#!/usr/bin/env python3
"""ship_tools.py <recomp folder> <game.json> <destination>: copies into the app the tools setup runs on the player's Mac,
and no others: those setup.py and the game's settings name ("lift.py"), and what those import or name in turn."""
import ast, json, os, re, shutil, sys

def main():
    here, game, dest = sys.argv[1:4]; tools = os.path.join(here, "tools")
    have = {f[:-3] for f in os.listdir(tools) if f.endswith(".py")}
    named = lambda text: set(re.findall(r"([A-Za-z0-9_-]+)\.py\b", text)) & have
    def uses(path):
        text = open(path, encoding="utf-8").read(); out = named(text)
        for n in ast.walk(ast.parse(text)):
            if isinstance(n, ast.Import): out |= {a.name.split(".")[0] for a in n.names}
            elif isinstance(n, ast.ImportFrom) and n.module: out.add(n.module.split(".")[0])
        return out & have
    todo = uses(os.path.join(here, "setup", "setup.py")) | named(json.dumps(json.load(open(game)))); ship = set()
    while todo:
        t = todo.pop(); ship.add(t); todo |= uses(os.path.join(tools, t + ".py")) - ship
    os.makedirs(dest, exist_ok=True)
    for t in sorted(ship): shutil.copy(os.path.join(tools, t + ".py"), dest)
    print("tools:", " ".join(sorted(ship)))

if __name__ == "__main__": main()
