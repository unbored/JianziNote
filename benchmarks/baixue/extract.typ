#import "/typst/typst-jianzi/track.typ": parse-track
#let library = cbor("/typst/typst-jianzi/assets/libraries/kai.cbor")
#let names = (library.glyphs.keys() + library.aliases.map(entry => entry.alias))
  .dedup().filter(name => name != "").sorted(key: name => -name.len())
#let leaves(item, role: "main") = {
  if item == none { () } else if item.kind == "normal" {
    ((role, item.text),)
  } else {
    let next = if item.kind == "annotation" { "annotation" } else { role }
    item.members.map(m => leaves(m, role: next)).join()
  }
}
#let score = read("/typst/jianpu/scores/白雪.typ")
#let parts = score.split("#qin-score(").slice(1)
#let sections = parts.map(part => {
  let track = part.split("```jianzi").at(1).split("```").first()
  let entries = parse-track(track, names: names).map(item => leaves(item)).join()
  let inline = part.matches(regex("#jianzi\\(\"([^\"]+)\"\\)")).map(m => ("inline", m.captures.first()))
  entries + inline
})
#metadata(sections) <workload>
