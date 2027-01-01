info = { id = "fine_walls", type = "slice.plugin", title = "Fine walls (upright only)" }

-- Prints each outer wall above the first layer in four passes. Every pass follows the
-- layer's own outline, so slopes look no smoother yet.
local PASSES = 4

function process_layer(layer)
    if layer.index == 1 then return end
    local height = layer.height / PASSES
    for _, wall in ipairs(layer:walls()) do
        if wall.role == "external" then
            for pass = 1, PASSES do
                layer:add_path{like = wall.id, points = layer:points(wall.id),
                               closed = wall.closed, z_below = layer.height - pass * height,
                               height = height}
            end
            layer:remove_wall(wall.id)
        end
    end
end
