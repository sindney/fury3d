_G._web_clicked = false
function OnTestClick()
    _G._web_clicked = true
end
local path = "Engine/Ui/WebInput.rml"
assert(GameUI.LoadDocument(path) == path)
GameUI.Show(path)
rmlui.contexts["main"]:Update()
