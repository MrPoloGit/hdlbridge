package math_real_pkg is
    constant DEPTH : integer := 100;
    -- ieee.math_real's own most common RTL idiom: a memory address width
    -- computed from its depth. ceil(log2(100)) = 7.
    constant ADDR_WIDTH : integer := integer(ceil(log2(real(DEPTH))));
end package math_real_pkg;
