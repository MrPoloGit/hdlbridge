package mem_pkg is
    constant DEPTH : integer := 100;
    -- The real-world ieee.math_real idiom this computes an address width
    -- from a memory depth with: ceil(log2(100)) = 7.
    constant ADDR_WIDTH : integer := integer(ceil(log2(real(DEPTH))));
end package mem_pkg;
