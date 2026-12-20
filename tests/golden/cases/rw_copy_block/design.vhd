entity design is
  port (d : in bit_vector(1 downto 0); y, z : out bit);
end;

-- Both processes read what they assign: each gets its copies in an 'always @*' block of its own.
architecture rtl of design is
  type mem_t is array (0 to 1) of bit_vector(0 downto 0);
  signal q : bit_vector(1 downto 0);
  signal s : mem_t := ("1", "0");
begin
  process (all) begin
    q <= d;
    y <= q(0);
  end process;

  process (all) begin
    s(1)(0) <= d(1);
    z <= s(0)(0) xor s(1)(0);
  end process;
end;
