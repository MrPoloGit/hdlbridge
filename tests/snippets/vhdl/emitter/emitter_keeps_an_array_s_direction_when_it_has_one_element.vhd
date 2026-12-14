entity e is
  generic (N : natural := 1);
  port (a : in bit; lowest, highest : out bit);
end e;
architecture rtl of e is
  type words_t is array (N-1 downto 0) of bit;
  signal words : words_t;
begin
  words <= (others => a);
  lowest <= words(words'low);
  highest <= words(words'high);
end rtl;
